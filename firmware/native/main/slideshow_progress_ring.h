#pragma once

#include "slide_geometry.h"

#include <array>
#include <cmath>

namespace espframe::native {

inline void paint_slideshow_progress_ring(uint16_t *frame, const Viewport &viewport, int progress_tenths,
                                          const uint16_t *photo = nullptr) {
  // On a reused frame the old ring is still present. Always blend from the
  // original photo so the track and partially covered edges never accumulate.
  if (!photo)
    photo = frame;
  constexpr int diameter = 32;
  constexpr int margin = 24;
  constexpr int outer_radius = diameter / 2;
  constexpr int inner_radius = 13;
  // Use doubled pixel centres so the half-pixel antialiasing bounds are
  // exact integers. Only the annulus needs space in the persistent mask.
  constexpr auto in_stroke = [](int x, int y) {
    const int dx = 2 * x + 1 - diameter;
    const int dy = 2 * y + 1 - diameter;
    constexpr int inner = 2 * inner_radius - 1;
    constexpr int outer = 2 * outer_radius + 1;
    const int squared = dx * dx + dy * dy;
    return squared > inner * inner && squared < outer * outer;
  };
  constexpr auto count = [=] {
    size_t total = 0;
    for (int y = 0; y < diameter; ++y)
      for (int x = 0; x < diameter; ++x)
        total += in_stroke(x, y);
    return total;
  }();
  struct Pixel {
    uint16_t clockwise_tenths;
    uint8_t coverage;
    uint8_t x;
    uint8_t y;
  };
  static const auto mask = [=] {
    std::array<Pixel, count> pixels{};
    size_t index = 0;
    for (uint8_t y = 0; y < diameter; ++y) {
      for (uint8_t x = 0; x < diameter; ++x) {
        if (!in_stroke(x, y))
          continue;
        const float dx = x + 0.5f - outer_radius;
        const float dy = y + 0.5f - outer_radius;
        const float radius = std::hypot(dx, dy);
        const float coverage = std::clamp(std::min(radius - inner_radius, outer_radius - radius) + 0.5f, 0.f, 1.f);
        const float angle = std::atan2(dx, -dy) * (1800.f / 3.14159265359f);
        pixels[index++] = {static_cast<uint16_t>(angle < 0 ? angle + 3600.f : angle),
                           static_cast<uint8_t>(coverage * 255), x, y};
      }
    }
    return pixels;
  }();

  for (const auto &pixel : mask) {
    // Four degrees at the middle of the stroke is about one pixel.
    constexpr int edge_tenths = 40;
    const unsigned fill = progress_tenths == 0 ? 0 : progress_tenths == 3600 ? 255
        : std::clamp((progress_tenths - pixel.clockwise_tenths + edge_tenths / 2) * 255 / edge_tenths, 0, 255);
    const unsigned white_coverage = (pixel.coverage * fill + 127) / 255;
    constexpr unsigned track_opacity = 51;  // 20% opaque black.
    const unsigned black_coverage = ((pixel.coverage - white_coverage) * track_opacity + 127) / 255;
    const auto photo_coverage = 255 - white_coverage - black_coverage;
    const auto offset = viewport.offset(viewport.width - margin - diameter + pixel.x, margin + pixel.y);
    const auto background = photo[offset];
    const auto blend = [white_coverage, photo_coverage](unsigned channel, unsigned white) {
      return (channel * photo_coverage + white * white_coverage + 127) / 255;
    };
    frame[offset] = static_cast<uint16_t>((blend(background >> 11, 31) << 11) |
                                          (blend((background >> 5) & 63, 63) << 5) |
                                          blend(background & 31, 31));
  }
}

}  // namespace espframe::native
