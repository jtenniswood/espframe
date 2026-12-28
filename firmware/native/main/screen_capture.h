#pragma once

#include "slide_geometry.h"

#include <atomic>
#include <cstdlib>
#include <memory>
#include <utility>

namespace espframe::native {

enum class CaptureResult { Ready, Asleep, Busy, NoMemory };

struct ScreenCapture {
  std::unique_ptr<uint16_t[], decltype(&std::free)> pixels{nullptr, std::free};
  int width{};
  int height{};

  // The panel scans in physical row order. Use the same viewport as the
  // painter, in small tiles so rotated reads stay local in the PSRAM cache.
  void copy_from(const uint16_t *panel, ScreenRotation rotation) {
    const Viewport view{rotation};
    width = view.width;
    height = view.height;
    constexpr int tile = 32;
    static_assert(panel_width % tile == 0 && panel_height % tile == 0);
    for (int top = 0; top < height; top += tile) {
      for (int left = 0; left < width; left += tile) {
        for (int y = top; y < top + tile; ++y) {
          const auto *source = panel + view.offset(left, y);
          auto *row = pixels.get() + y * width + left;
          for (int x = 0; x < tile; ++x)
            row[x] = source[x * view.x_stride];
        }
      }
    }
  }
};

CaptureResult capture_screen(ScreenCapture &capture);

// The player owns the scanout buffers. It only ever writes into this slot,
// never into an HTTP task's stack or a buffer that task could free on timeout.
class CaptureRequest {
 public:
  bool submit() {
    State idle = State::Idle;
    return state_.compare_exchange_strong(idle, State::Pending);
  }

  bool ready() const { return state_.load() == State::Done; }

  template<class Allocate>
  void service(bool awake, const uint16_t *panel, ScreenRotation rotation, Allocate allocate) {
    if (state_.load(std::memory_order_relaxed) != State::Pending)
      return;
    State pending = State::Pending;
    if (!state_.compare_exchange_strong(pending, State::Copying))
      return;

    result_ = CaptureResult::Asleep;
    if (awake) {
      image_.pixels.reset(static_cast<uint16_t *>(allocate(pixel_count * sizeof(uint16_t))));
      result_ = CaptureResult::NoMemory;
      if (image_.pixels) {
        image_.copy_from(panel, rotation);
        result_ = CaptureResult::Ready;
      }
    }

    State copying = State::Copying;
    if (!state_.compare_exchange_strong(copying, State::Done)) {
      // The caller timed out during the copy. Discard it before accepting another.
      image_ = {};
      state_ = State::Idle;
    }
  }

  // Called by the successful submitter once, either on completion or timeout.
  CaptureResult finish(ScreenCapture &capture) {
    auto state = state_.load();
    while (state == State::Pending || state == State::Copying) {
      if (state_.compare_exchange_strong(state, state == State::Pending ? State::Idle : State::Abandoned))
        return CaptureResult::Busy;
    }
    if (state != State::Done)
      return CaptureResult::Busy;
    const auto result = result_;
    capture = std::exchange(image_, {});
    state_ = State::Idle;
    return result;
  }

 private:
  enum class State { Idle, Pending, Copying, Abandoned, Done };
  std::atomic<State> state_{State::Idle};
  ScreenCapture image_;
  CaptureResult result_{CaptureResult::Busy};
};

}  // namespace espframe::native
