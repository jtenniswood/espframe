#pragma once

#include "photo_metadata.h"
#include "photo_orientation.h"
#include "slide_geometry.h"

#include <algorithm>
#include <array>

namespace espframe::native {

using AssetId = std::array<char, 37>;

struct PhotoSlide {
  AssetId primary{};
  AssetId companion{};
  PhotoMetadata metadata{};
#if NATIVE_OFFLINE_PHOTOS
  uint64_t offline_revision{};
  uint32_t offline_bytes{};
  uint64_t offline_companion_revision{};
  uint32_t offline_companion_bytes{};
  uint32_t online_selection_generation{};
  bool offline_recent : 1 {};
  bool offline_companion_recent : 1 {};
  bool offline_confirmed : 1 {};
  bool offline_companion_confirmed : 1 {};
#endif
  PhotoOrientation thumbnail_orientation{PhotoOrientation::Any};

  // Remember a completed lookup even if the asset has no EXIF. The search
  // date takes precedence. Only changes to visible fields need a redraw.
  bool apply_caption_details(const PhotoMetadata &details, const PhotoMetadataSettings &captions) {
    const bool changed_location = captions.show_location &&
                                  (metadata.city != details.city || metadata.country != details.country);
    const bool changed_date = captions.show_date && !metadata.capture_day && details.capture_day;
    metadata.city = details.city;
    metadata.country = details.country;
    metadata.location_known = true;
    if (!metadata.capture_day)
      metadata.capture_day = details.capture_day;
    return changed_location || changed_date;
  }
};

// Keep recent Immich IDs, while the slide cache separately owns decoded pixels.
// Slide zero is the startup scene and is never written to this history.
class PhotoHistory {
 public:
  static constexpr SlideIndex capacity = 128;

  SlideIndex first() const { return this->first_; }
  SlideIndex next() const { return this->next_; }

  void start_at(SlideIndex slide) { this->first_ = this->next_ = slide; }

  PhotoSlide *find(SlideIndex slide) {
    if (slide < this->first_ || slide >= this->next_)
      return nullptr;
    return &this->entries_[slide % capacity];
  }

  void append(const PhotoSlide &photo) {
    this->entries_[this->next_ % capacity] = photo;
    ++this->next_;
    this->first_ = std::max(this->first_, this->next_ - capacity);
  }

#if NATIVE_OFFLINE_PHOTOS
  // The next catalogue is written in order. Record exact matches for
  // recent history as it is written, without rescanning the card on a swipe.
  void begin_offline_refresh() {
    for (auto slide = this->first_; slide < this->next_; ++slide) {
      auto &entry = this->entries_[slide % capacity];
      entry.offline_confirmed = false;
      entry.offline_companion_confirmed = false;
    }
  }

  void confirm_offline_preview(const AssetId &id, uint64_t revision) {
    for (auto slide = this->first_; slide < this->next_; ++slide) {
      auto &entry = this->entries_[slide % capacity];
      if (entry.offline_bytes && entry.offline_revision == revision && entry.primary == id)
        entry.offline_confirmed = true;
      if (entry.offline_companion_bytes && entry.offline_companion_revision == revision && entry.companion == id)
        entry.offline_companion_confirmed = true;
    }
  }

  void finish_offline_refresh(bool retained_recent, bool require_pairs) {
    for (auto slide = this->first_; slide < this->next_; ++slide) {
      auto &entry = this->entries_[slide % capacity];
      if (!entry.offline_bytes)
        continue;
      const bool keep_primary = entry.offline_confirmed || (retained_recent && entry.offline_recent);
      const bool keep_companion = entry.offline_companion_confirmed || (retained_recent && entry.offline_companion_recent);
      if (!keep_primary || (require_pairs && entry.offline_companion_bytes && !keep_companion)) {
        entry = {};
        continue;
      }
      if (!keep_companion) {
        entry.companion = {};
        entry.offline_companion_revision = 0;
        entry.offline_companion_bytes = 0;
      }
      entry.offline_recent &= !entry.offline_confirmed;
      entry.offline_companion_recent &= keep_companion && !entry.offline_companion_confirmed;
    }
  }

  void revoke_offline_previews() {
    this->begin_offline_refresh();
    this->finish_offline_refresh(false, false);
  }
#endif

  bool recently_seen(const AssetId &id, SlideIndex count) const {
    const auto begin = std::max(this->first_, this->next_ - count);
    for (auto slide = begin; slide < this->next_; ++slide) {
      const auto &entry = this->entries_[slide % capacity];
      if (entry.primary == id || entry.companion == id)
        return true;
    }
    return false;
  }

 private:
  std::array<PhotoSlide, capacity> entries_{};
  SlideIndex first_{1};
  SlideIndex next_{1};
};

}  // namespace espframe::native
