#include "clock_overlay.h"

#include "esp_heap_caps.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace espframe::native {
namespace {

constexpr unsigned mix_channel(unsigned from, unsigned to, unsigned alpha) {
  return (from * (255 - alpha) + to * alpha + 127) / 255;
}

uint16_t mix_rgb565(uint16_t from, uint16_t to, unsigned alpha) {
  return static_cast<uint16_t>((mix_channel(from >> 11, to >> 11, alpha) << 11) |
      (mix_channel((from >> 5) & 63, (to >> 5) & 63, alpha) << 5) | mix_channel(from & 31, to & 31, alpha));
}

struct GlyphBlend {
  std::array<uint8_t, 32> red_and_blue;
  std::array<uint8_t, 64> green;

  uint16_t apply(uint16_t from) const {
    return static_cast<uint16_t>((red_and_blue[from >> 11] << 11) |
        (green[(from >> 5) & 63] << 5) | red_and_blue[from & 31]);
  }
};

constexpr auto glyph_blends(bool shadow_layer) {
  std::array<GlyphBlend, 16> blends{};
  for (unsigned alpha = 0; alpha < blends.size(); ++alpha) {
    const unsigned opacity = alpha * 17;
    auto &blend = blends[alpha];
    for (unsigned c = 0; c < blend.red_and_blue.size(); ++c)
      blend.red_and_blue[c] = mix_channel(c, shadow_layer ? 0 : 31, opacity);
    for (unsigned c = 0; c < blend.green.size(); ++c)
      blend.green[c] = mix_channel(c, shadow_layer ? 0 : 63, opacity);
  }
  return blends;
}

// The atlas has 16 coverage levels, all blended against white or black.
// Keep blend arithmetic out of the per-frame clock draw during a swipe.
constexpr auto face_blends = glyph_blends(false);
constexpr auto shadow_blends = glyph_blends(true);

}  // namespace

ClockOverlay::~ClockOverlay() { heap_caps_free(underlays_); }

bool ClockOverlay::init(const ClockSettings &settings, const uint8_t *atlas, bool snapshots,
                        ScreenRotation rotation) {
  atlas_ = atlas;
  shown_ = settings.show;
  twelve_hour_ = settings.twelve_hour();
  set_rotation(rotation);
  if (snapshots)
    underlays_ = static_cast<Underlays *>(heap_caps_malloc(sizeof(Underlays), MALLOC_CAP_SPIRAM));
  return !snapshots || underlays_ != nullptr;
}

bool ClockOverlay::set_shown(bool shown) {
  if (shown == shown_)
    return false;
  shown_ = shown;
  return true;
}

void ClockOverlay::set_rotation(ScreenRotation rotation) {
  rotation_ = rotation;
  latest_slot_.reset();
  pinned_slot_.reset();
  const Viewport viewport{rotation};
  const int top = viewport.height - first_column - columns;
  const int first = viewport.offset(first_row + (viewport.x_stride < 0 ? rows - 1 : 0),
                                    top + (viewport.y_stride < 0 ? columns - 1 : 0));
  physical_row_ = first / panel_width;
  physical_column_ = first % panel_width;
  physical_rows_ = viewport.portrait ? columns : rows;
  physical_columns_ = viewport.portrait ? rows : columns;
}

bool ClockOverlay::update(const std::optional<std::tm> &local) {
  if (!atlas_)
    return false;
  std::array<char, 6> next{};
  if (local) {
    int hour = local->tm_hour;
    if (twelve_hour_)
      hour = (hour + 11) % 12 + 1;
    next = {twelve_hour_ && hour < 10 ? ' ' : static_cast<char>('0' + hour / 10),
            static_cast<char>('0' + hour % 10), ':', static_cast<char>('0' + local->tm_min / 10),
            static_cast<char>('0' + local->tm_min % 10), '\0'};
  }
  if (next == text_)
    return false;
  text_ = next;
  return shown_;
}

void ClockOverlay::draw(uint16_t *frame, bool remember_underlay, uint8_t opacity) {
  const bool painted = visible() && opacity != 0;
  if (remember_underlay) {
    latest_slot_.reset();
    if (painted && underlays_) {
      // Never overwrite the held frame's patch while a fade resumes.
      latest_slot_ = pinned_slot_ == 0 ? 1 : 0;
      auto *latest = underlays_->slots[*latest_slot_].data();
      for (int row = 0; row < physical_rows_; ++row)
        std::memcpy(latest + row * physical_columns_,
                    frame + (physical_row_ + row) * panel_width + physical_column_, physical_columns_ * sizeof(*frame));
    }
  }
  if (!painted)
    return;
  const Viewport viewport{rotation_};
  for (const bool shadow : {true, false}) {
    const auto &palette = shadow ? shadow_blends : face_blends;
    const unsigned layer_strength = shadow ? shadow_strength_ : default_text_shadow_level;
    if (layer_strength == 0)
      continue;
    // Fading and shadow strength can round nonzero coverage down to zero.
    // Skip those pixels before touching the framebuffer in external RAM.
    std::array<const GlyphBlend *, 16> blends{};
    unsigned first_visible = 1;
    for (unsigned coverage = 1; coverage < blends.size(); ++coverage) {
      const auto alpha = text_alpha(coverage, opacity, 255, layer_strength);
      blends[coverage] = &palette[alpha];
      if (alpha == 0)
        first_visible = coverage + 1;
    }
    if (first_visible == blends.size())
      continue;
    const bool opaque_face = !shadow && opacity == 255;
    const int padding = shadow ? shadow_padding : 0;
    const int height = shadow ? shadow_height : glyph_height;
    const int width = shadow ? shadow_width : glyph_width;
    const int stride = height / 2;
    const auto *bitmap = atlas_ + (shadow ? face_atlas_size : 0);
    const int top = viewport.height - 1 - face_top_column - padding;
    int left = face_first_row - padding;
    for (const char ch : text_) {
      if (ch == '\0')
        break;
      if (ch == ' ')
        continue;
      const int digit = ch == ':' ? 10 : ch - '0';
      const auto *mask = bitmap + digit * width * stride;
      const int advance = ch == ':' ? colon_advance : digit_advance;
      for (int x = 0; x < advance + 2 * padding; ++x) {
        auto *column = frame + viewport.offset(left + x, top);
        const auto *ink = mask + x * stride;
        // Skip transparent runs four pixels at a time. Atlas columns
        // contain an even number of bytes on both layers.
        static_assert(glyph_height % 4 == 0 && shadow_height % 4 == 0);
        for (int start = 0; start < stride; start += 2) {
          uint16_t block;
          std::memcpy(&block, ink + start, sizeof(block));
          if (block == 0)
            continue;
          const auto bytes = std::bit_cast<std::array<uint8_t, 2>>(block);
          for (int pair = start; pair < start + 2; ++pair) {
            const auto packed = bytes[pair - start];
            if (packed == 0)
              continue;
            for (int half = 0; half < 2; ++half) {
              const unsigned coverage = half == 0 ? packed >> 4 : packed & 15;
              if (coverage < first_visible)
                continue;
              auto &pixel = column[(2 * pair + half) * viewport.y_stride];
              pixel = opaque_face && coverage == 15 ? 0xffff : blends[coverage]->apply(pixel);
            }
          }
        }
      }
      left += advance;
    }
  }
}

void ClockOverlay::pin_underlay() {
  pinned_slot_ = latest_slot_;
}

void ClockOverlay::restore_slide_slice(uint16_t *frame, int source, int target, int count) const {
  if (!pinned_slot_)
    return;
  const auto *pinned = underlays_->slots[*pinned_slot_].data();
  if (portrait_screen(rotation_)) {
    const int begin = std::max(source, physical_column_);
    const int end = std::min(source + count, physical_column_ + physical_columns_);
    if (begin >= end)
      return;
    for (int row = 0; row < physical_rows_; ++row)
      std::memcpy(frame + (physical_row_ + row) * panel_width + target + begin - source,
                  pinned + row * physical_columns_ + begin - physical_column_,
                  (end - begin) * sizeof(*frame));
  } else {
    const int end = std::min(source + count, physical_row_ + physical_rows_);
    for (int row = std::max(source, physical_row_); row < end; ++row)
      std::memcpy(frame + (target + row - source) * panel_width + physical_column_,
                  pinned + (row - physical_row_) * physical_columns_, physical_columns_ * sizeof(*frame));
  }
}

void ClockOverlay::restore_blend(uint16_t *frame, const uint16_t *target, uint8_t opacity) const {
  if (!pinned_slot_)
    return;
  const auto *pinned = underlays_->slots[*pinned_slot_].data();
  for (int row = 0; row < physical_rows_; ++row) {
    const auto offset = (physical_row_ + row) * panel_width + physical_column_;
    for (int column = 0; column < physical_columns_; ++column)
      frame[offset + column] = mix_rgb565(pinned[row * physical_columns_ + column], target[offset + column], opacity);
  }
}

}  // namespace espframe::native
