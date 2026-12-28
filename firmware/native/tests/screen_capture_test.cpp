#include "frame_slots.h"
#include "screen_capture.h"

#include <cassert>
#include <vector>

using namespace espframe::native;

int main() {
  for (const unsigned count : {2u, 3u}) {
    FrameSlots slots{count};
    const auto incoming = slots.writable();
    slots.submit(incoming);
    assert(slots.presented() == FrameSlots::none);
    slots.latch();
    assert(slots.presented() == incoming && slots.writable() != incoming);
  }

  CaptureRequest request;
  ScreenCapture image;
  std::vector<uint16_t> panel(pixel_count);
  for (int i = 0; i < pixel_count; ++i)
    panel[i] = static_cast<uint16_t>(i ^ (i >> 16));
  int allocations = 0;
  const auto allocate = [&](size_t bytes) {
    ++allocations;
    assert(bytes == pixel_count * sizeof(uint16_t));
    return std::malloc(bytes);
  };

  // An idle device, a sleeping screen and a timeout before pickup all avoid allocation.
  constexpr auto normal = ScreenRotation::Normal;
  request.service(true, panel.data(), normal, allocate);
  assert(request.submit() && !request.submit());
  request.service(false, nullptr, normal, allocate);
  assert(request.ready() && request.finish(image) == CaptureResult::Asleep && !image.pixels);
  assert(request.submit() && request.finish(image) == CaptureResult::Busy);
  request.service(true, panel.data(), normal, allocate);
  assert(allocations == 0);

  assert(request.submit());
  request.service(true, panel.data(), normal, [](size_t) -> void * { return nullptr; });
  assert(request.finish(image) == CaptureResult::NoMemory && !image.pixels);

  // Expire the HTTP request just after the player claims it. The late copy
  // cannot be reused by another request or published to the timed-out one.
  assert(request.submit());
  request.service(true, panel.data(), normal, [&](size_t bytes) {
    assert(request.finish(image) == CaptureResult::Busy);
    assert(!request.submit());
    return allocate(bytes);
  });
  assert(!request.ready() && !image.pixels);

  for (auto rotation : {normal, ScreenRotation::UpsideDown, ScreenRotation::Clockwise, ScreenRotation::Counterclockwise}) {
    assert(request.submit());
    request.service(true, panel.data(), rotation, allocate);
    assert(request.ready() && !request.submit());
    assert(request.finish(image) == CaptureResult::Ready);
    assert(!request.ready() && image.pixels && image.pixels.get() != panel.data());
    const bool landscape = rotation == normal || rotation == ScreenRotation::UpsideDown;
    assert(image.width == (landscape ? 1280 : 800));
    assert(image.height == (landscape ? 800 : 1280));
    for (int y = 0; y < image.height; ++y) {
      for (int x = 0; x < image.width; ++x) {
        const int row = landscape ? x : y;
        const int col = landscape ? panel_width - 1 - y : x;
        const int offset = row * panel_width + col;
        const bool reversed = rotation == ScreenRotation::UpsideDown || rotation == ScreenRotation::Clockwise;
        assert(image.pixels[y * image.width + x] == panel[reversed ? pixel_count - 1 - offset : offset]);
      }
    }
  }
  assert(allocations == 5);
}
