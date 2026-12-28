#pragma once

#include "slide_geometry.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace espframe::native {

// UI task owns the index and slot states. The producer owns the pixels in an
// outstanding lease until it sends the completion back to the UI task.
class SlideCache {
 public:
  static constexpr size_t minimum_capacity = 6;
  static constexpr size_t capacity = 9;
  using Buffers = std::array<uint16_t *, capacity>;

  struct Lease {
    uint16_t *pixels;  // Null for a caption request, which only identifies a ready revision.
    SlideIndex slide;
    size_t slot;
    uint32_t ticket;
    bool replacement{};
    bool layout_caption{};
  };

  explicit SlideCache(const Buffers &buffers) : buffers_(buffers) {}

  // The UI owns this lease until the zoom worker completes or acknowledges cancellation.
  struct ReadLease {
    const uint16_t *pixels;
    size_t slot;
    uint32_t revision;
    uint32_t ticket;
  };

  std::optional<ReadLease> pin_ready(SlideIndex slide) {
    if (read_)
      return std::nullopt;
    const auto slot = ready_slot(slide);
    if (!slot)
      return std::nullopt;
    read_ = ReadLease{buffers_[*slot], *slot, entries_[*slot].ticket, ++ticket_};
    return read_;
  }

  bool release(const ReadLease &lease) {
    if (!read_ || read_->ticket != lease.ticket)
      return false;
    read_.reset();
    return true;
  }

  bool is_current(SlideIndex slide, const ReadLease &lease) const {
    const auto slot = ready_slot(slide);
    return slot == lease.slot && entries_[*slot].ticket == lease.revision;
  }

  size_t size() const {
    size_t allocated = 0;
    for (const auto *buffer : buffers_)
      allocated += buffer != nullptr;
    return allocated;
  }

  std::optional<size_t> ready_slot(SlideIndex slide) const {
    for (size_t index = 0; index < capacity; ++index) {
      const auto &entry = this->entries_[index];
      if (entry.state == State::Ready && entry.slide == slide)
        return index;
    }
    return std::nullopt;
  }

  const uint16_t *find(SlideIndex slide) const {
    const auto slot = ready_slot(slide);
    return slot ? buffers_[*slot] : nullptr;
  }

  SlideRange ready_range(SlideIndex center, SlideRange available) const {
    // Even if the center is missing, at most capacity consecutive neighbors
    // can be ready on either side. Put the center at bit capacity.
    static_assert(2 * capacity < 32);
    uint32_t occupied = 0;
    for (const auto &entry : entries_) {
      if (entry.state != State::Ready)
        continue;
      // Unsigned subtraction also rejects distant slides across the sign boundary.
      const auto bit = static_cast<uint64_t>(entry.slide) - static_cast<uint64_t>(center) + capacity;
      if (bit <= 2 * capacity)
        occupied |= uint32_t{1} << bit;
    }
    SlideRange ready{center, center};
    for (uint32_t bit = 1u << (capacity - 1); ready.first > available.first && (occupied & bit); bit >>= 1)
      --ready.first;
    for (uint32_t bit = 1u << (capacity + 1); ready.last < available.last && (occupied & bit); bit <<= 1)
      ++ready.last;
    return ready;
  }

  // Each slide has at most one ready slot, even during a replacement.
  // Count the whole window once instead of trying to reserve each hit.
  bool window_ready(SlideRange window) const {
    SlideIndex ready = 0;
    for (const auto &entry : entries_) {
      if (entry.state == State::Ready && !entry.needs_refresh && window.contains(entry.slide))
        ++ready;
    }
    return ready == window.last - window.first + 1;
  }

  bool has_thumbnail(SlideIndex slide) const {
    for (const auto &entry : entries_) {
      if (entry.state == State::Ready && entry.slide == slide)
        return entry.thumbnail;
    }
    return false;
  }

  enum class Prefetch { Load, Skip, Refresh };

  Prefetch prefetch_action(SlideIndex slide) const {
    const auto slot = ready_slot(slide);
    if (!slot)
      return Prefetch::Load;
    return entries_[*slot].needs_refresh ? Prefetch::Refresh : Prefetch::Skip;
  }

  bool needs_refresh(SlideIndex slide) const {
    return prefetch_action(slide) == Prefetch::Refresh;
  }

  void mark_ready_for_refresh() {
    for (auto &entry : this->entries_) {
      if (entry.state == State::Ready)
        entry.needs_refresh = true;
    }
  }

  void mark_captions_for_refresh() {
    for (auto &entry : entries_) {
      if (entry.state == State::Ready)
        entry.caption_needs_layout = true;
    }
  }

  void mark_waiting_captions_for_refresh() {
    for (auto &entry : this->entries_) {
      if (entry.state == State::Ready && entry.caption_waiting_for_time) {
        entry.caption_waiting_for_time = false;
        entry.caption_needs_layout = true;
      }
    }
  }

  void stop_refresh(SlideIndex slide) {
    for (auto &entry : this->entries_) {
      if (entry.state == State::Ready && entry.slide == slide)
        entry.needs_refresh = false;
    }
  }

  bool needs_caption_details(SlideIndex slide) const {
    const auto slot = ready_slot(slide);
    return slot && entries_[*slot].caption_waiting_for_details;
  }

  // A caption fetch does not reserve a pixel buffer or invalidate a zoom reader.
  std::optional<Lease> caption_request(SlideIndex slide) const {
    const auto slot = ready_slot(slide);
    if (!slot)
      return {};
    const auto &entry = entries_[*slot];
    if (!entry.caption_needs_layout && (entry.thumbnail || entry.needs_refresh || !entry.caption_waiting_for_details))
      return {};
    return Lease{nullptr, slide, *slot, entry.ticket, true, entry.caption_needs_layout};
  }

  bool complete_caption(const Lease &request, bool waiting_for_time, bool waiting_for_details = false,
                        bool updated = true) {
    if (request.pixels || request.slot >= capacity)
      return false;
    auto &entry = entries_[request.slot];
    if (entry.state != State::Ready || entry.slide != request.slide || entry.ticket != request.ticket ||
        entry.caption_needs_layout != request.layout_caption ||
        (!request.layout_caption && !entry.caption_waiting_for_details))
      return false;
    entry.caption_needs_layout = false;
    if (updated)
      entry.caption_waiting_for_time = waiting_for_time;
    // Only a local layout can schedule a detail lookup. A failed lookup stops here.
    entry.caption_waiting_for_details = request.layout_caption && waiting_for_details;
    return true;
  }

  std::optional<Lease> reserve(SlideIndex slide, SlideIndex keep_first, SlideIndex keep_last, bool replacement = false) {
    if (replacement && !find(slide))
      return std::nullopt;
    size_t empty = capacity;
    size_t evict = capacity;
    uint64_t evict_distance{};
    for (size_t index = 0; index < capacity; ++index) {
      if (!this->buffers_[index])
        continue;
      const auto &entry = this->entries_[index];
      const bool replaces_ready = replacement && entry.state == State::Ready && entry.slide == slide;
      if (entry.state != State::Empty && entry.slide == slide && !replaces_ready)
        return std::nullopt;
      if (read_ && read_->slot == index)
        continue;
      if (entry.state == State::Empty) {
        empty = index;
      } else if (empty == capacity && entry.state == State::Ready && !replaces_ready &&
                 (entry.slide < keep_first || entry.slide > keep_last)) {
        // Subtract in unsigned space. The distance between two valid
        // indices can be greater than INT64_MAX.
        const auto distance = entry.slide < keep_first
                                  ? static_cast<uint64_t>(keep_first) - static_cast<uint64_t>(entry.slide)
                                  : static_cast<uint64_t>(entry.slide) - static_cast<uint64_t>(keep_last);
        if (evict == capacity || distance > evict_distance) {
          evict = index;
          evict_distance = distance;
        }
      }
    }
    const auto available = empty != capacity ? empty : evict;
    if (available == capacity)
      return std::nullopt;

    const auto ticket = ++this->ticket_;
    this->entries_[available] = {State::Preparing, slide, ticket};
    return Lease{this->buffers_[available], slide, available, ticket, replacement};
  }

  bool complete(const Lease &lease, bool ready, bool caption_waiting_for_time = false,
                bool caption_waiting_for_details = false, bool thumbnail = false) {
    if (lease.slot >= capacity)
      return false;
    auto &entry = this->entries_[lease.slot];
    if (entry.state != State::Preparing || entry.ticket != lease.ticket || entry.slide != lease.slide)
      return false;
    if (ready && lease.replacement) {
      for (auto &previous : this->entries_) {
        if (previous.state == State::Ready && previous.slide == lease.slide)
          previous.state = State::Empty;
      }
    }
    entry.state = ready ? State::Ready : State::Empty;
    entry.thumbnail = ready && thumbnail;
    entry.caption_waiting_for_time = ready && caption_waiting_for_time;
    entry.caption_waiting_for_details = ready && caption_waiting_for_details;
    return true;
  }

  template <typename Predicate>
  void discard_ready_slots(SlideIndex keep, const Predicate &discard) {
    for (size_t slot = 0; slot < capacity; ++slot) {
      auto &entry = this->entries_[slot];
      if (entry.state == State::Ready && entry.slide != keep && discard(slot))
        entry = {};
    }
  }

  void discard_other_ready_slides(SlideIndex keep, bool keep_caption = false) {
    for (auto &entry : this->entries_) {
      if (entry.state == State::Ready) {
        if (entry.slide != keep)
          entry.state = State::Empty;
        entry.needs_refresh = false;
        if (!keep_caption) {
          entry.caption_needs_layout = false;
          entry.caption_waiting_for_time = false;
          entry.caption_waiting_for_details = false;
        }
      }
    }
  }

 private:
  enum class State { Empty, Preparing, Ready };
  struct Entry {
    State state{State::Empty};
    SlideIndex slide{};
    uint32_t ticket{};
    bool needs_refresh{};
    bool caption_needs_layout{};
    bool caption_waiting_for_time{};
    bool caption_waiting_for_details{};
    bool thumbnail{};
  };

  Buffers buffers_;
  std::array<Entry, capacity> entries_{};
  uint32_t ticket_{};
  std::optional<ReadLease> read_;
};

}  // namespace espframe::native
