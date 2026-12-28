#pragma once

#include "immich_selection.h"

#include <algorithm>
#include <tuple>
#include <utility>

namespace espframe::native {

// Merge the newest-first metadata searches for a single pass. Keep at most
// one page per filter branch, independent of the number of matching photos.
class PhotoCycle {
 public:
  struct Page {
    uint32_t number{1};
    size_t count{photo_search_batch};
    std::string cursor;

    void shrink() {
      // A legacy page number is relative to the requested size. A structured
      // cursor already identifies the offset and must be reused unchanged.
      number = 1 + (number - 1) * (count / 4);
      count = 4;
    }
  };

  void reset() {
    streams_.clear();
    unpaired_.reset();
  }

  // Only called when the previous batch (including retries) has drained.
  void begin(size_t branches) {
    if (!more()) {
      // A natural wrap can complete an odd pair. A selection change calls
      // reset() separately and drops the waiting portrait too.
      streams_.clear();
      streams_.resize(branches);
    }
  }

  bool more() const {
    return std::ranges::any_of(streams_, [](const Stream &s) { return !s.done || !s.photos.empty(); });
  }

  std::optional<size_t> refill() const {
    for (size_t i = 0; i < streams_.size(); ++i) {
      if (!streams_[i].done && streams_[i].photos.empty())
        return i;
    }
    return {};
  }

  Page &page(size_t index) { return streams_[index].page; }

  void accept(size_t index, PhotoSearchResult &&response) {
    if (!response.valid)
      return;
    auto &stream = streams_[index];
    auto &page = stream.page;
    if (!response.next_cursor.empty() && response.next_cursor != page.cursor)
      page.cursor = std::move(response.next_cursor);
    else if (response.has_next_page(page.number))
      page.number = response.next_page;
    else
      stream.done = true;
    stream.photos = std::move(response.photos);
    // An insertion before an offset can push the previous page's tail
    // into this one. Skip the overlap without retaining the whole pass.
    const auto tail = std::ranges::find(stream.photos, stream.last, &ImmichPhoto::id);
    if (tail != stream.photos.end())
      stream.photos.erase(stream.photos.begin(), tail + 1);
    if (!stream.photos.empty())
      stream.last = stream.photos.back().id;
    std::reverse(stream.photos.begin(), stream.photos.end());
  }

  // A required portrait pair can straddle two pages or two passes.
  void defer_portrait(const ImmichPhoto &photo) { unpaired_ = photo; }

  std::vector<ImmichPhoto> take() {
    std::vector<ImmichPhoto> batch;
    // Don't advance past an unknown head, even if a locally filtered page
    // contained no matches. A later page may overlap another branch.
    while (batch.size() < photo_search_batch && !refill()) {
      const ImmichPhoto *next = nullptr;
      for (const auto &stream : streams_) {
        if (stream.photos.empty())
          continue;
        // Both Immich APIs order metadata by fileCreatedAt, then asset ID.
        const auto &candidate = stream.photos.back();
        if (!next || std::tie(candidate.file_created_at, candidate.id) > std::tie(next->file_created_at, next->id))
          next = &candidate;
      }
      if (!next)
        break;
      // Keep the next pass's copy of a waiting portrait out of this batch.
      // Finishing a pair removes its companion from the queue by asset ID.
      if (!batch.empty() && unpaired_ && unpaired_->id == next->id)
        break;
      if (batch.empty()) {
        batch.reserve(photo_search_batch);
        if (unpaired_ && unpaired_->id != next->id)
          batch.push_back(*unpaired_);
      }
      batch.push_back(*next);
      for (auto &stream : streams_) {
        if (!stream.photos.empty() && stream.photos.back().id == batch.back().id)
          stream.photos.pop_back();
      }
    }
    // A filtered-out final page doesn't mean the whole selection is empty.
    if (!batch.empty() ||
        (unpaired_ && !more() && std::ranges::all_of(streams_, [](const Stream &s) { return !s.last[0]; })))
      unpaired_.reset();
    return batch;
  }

 private:
  struct Stream {
    Page page;
    std::vector<ImmichPhoto> photos;
    AssetId last{};
    bool done{};
  };
  std::vector<Stream> streams_;
  std::optional<ImmichPhoto> unpaired_;
};

}  // namespace espframe::native
