#pragma once

#include "photo_framing.h"
#include "photo_orientation.h"
#include "preparation_checkpoint.h"
#include "slide_geometry.h"

#include <cstddef>
#include <cstdint>

namespace espframe::native {

class P4JpegDecoder;
enum class PreviewTarget { Slide, PairPane, OptionalPair, RequiredPair };

struct PreviewLayout {
  PreviewTarget target{PreviewTarget::Slide};
  DisplayMode photo{DisplayMode::Fit};
  DisplayMode pair{DisplayMode::Fit};
  ScreenRotation rotation{ScreenRotation::Normal};
  SinglePortraitFraming single_portrait{SinglePortraitFraming::FollowPhotos};

  DisplayMode single_mode(bool portrait) const {
    return portrait && single_portrait == SinglePortraitFraming::Fit ? DisplayMode::Fit : photo;
  }
};
inline bool is_jpeg_preview(const uint8_t *encoded, size_t length) {
  return length >= 2 && encoded[0] == 0xff && encoded[1] == 0xd8;
}
bool is_webp_preview(const uint8_t *encoded, size_t length);

// Reuse the displayed pixels if the original compressed preview has been evicted.
bool reframe_cached_photo(uint16_t *destination, const uint16_t *source, ScreenRotation from,
                          ScreenRotation to, bool paired, DisplayMode mode, PreparationCheckpoint checkpoint);

void paint_portrait_pair_divider(uint16_t *panel, ScreenRotation rotation, PairDivider divider);

// Header details from the most recent decode, even if no pixels were produced.
struct PreviewInfo {
  static constexpr unsigned max_side = 4096;
  static constexpr unsigned max_megapixels = 4;

  const char *format{};
  unsigned width{};
  unsigned height{};
  bool animated{};
  bool incomplete{};

  bool exceeds_side_limit() const { return width > max_side || height > max_side; }
  bool exceeds_pixel_limit() const { return uint64_t{width} * height > max_megapixels * 1'000'000; }
  bool supported() const {
    return width && height && !animated && !exceeds_side_limit() && !exceeds_pixel_limit();
  }
};

// Worker-owned packed RGB565 preview. Retain the primary until the optional
// companion is ready so a single photo can still fill the slide on failure.
class DecodedPreview {
 public:
  enum class Result { Ready, Invalid, NoMemory, Interrupted, OrientationMismatch };

  DecodedPreview() = default;
  ~DecodedPreview();
  DecodedPreview(const DecodedPreview &) = delete;
  DecodedPreview &operator=(const DecodedPreview &) = delete;

  Result decode(const uint8_t *encoded, size_t length, PreviewLayout layout = {},
                P4JpegDecoder *hardware = nullptr, PreparationCheckpoint checkpoint = {},
                PhotoOrientation orientation = PhotoOrientation::Any);
  const PreviewInfo &info() const { return info_; }
  bool portrait() const { return this->portrait_; }
  bool hardware_jpeg() const { return this->hardware_jpeg_; }
  bool render(uint16_t *panel, const DecodedPreview *companion = nullptr, DisplayMode pair_mode = DisplayMode::Fit,
              ScreenRotation rotation = ScreenRotation::Normal, PreparationCheckpoint checkpoint = {}) const;

 private:
  enum class HorizontalAlignment { Left, Center, Right };
  bool paint_(uint16_t *panel, int x, int width, DisplayMode mode, HorizontalAlignment alignment, ScreenRotation rotation,
              PreparationCheckpoint checkpoint) const;

  PreviewInfo info_{};
  uint16_t *pixels_{};
  int width_{};
  int height_{};
  DisplayMode display_mode_{DisplayMode::Fit};
  bool portrait_{};
  bool hardware_jpeg_{};
};

}  // namespace espframe::native
