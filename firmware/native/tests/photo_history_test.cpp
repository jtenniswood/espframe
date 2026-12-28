#include "photo_history.h"

#include <cassert>
#include <cstdio>

using namespace espframe::native;

AssetId photo(SlideIndex slide) {
  AssetId id{};
  std::snprintf(id.data(), id.size(), "photo-%lld", static_cast<long long>(slide));
  return id;
}

void test_caption_details() {
  using namespace std::chrono;
  PhotoSlide pair{photo(1), photo(2)};
  pair.metadata.capture_day = sys_days{year{2024}/2/29};
  PhotoMetadata details;
  details.capture_day = sys_days{year{2024}/3/1};
  PhotoMetadataSettings captions;
  assert(!pair.apply_caption_details(details, captions));
  assert(pair.metadata.location_known && pair.metadata.capture_day == sys_days{year{2024}/2/29});
  details.country[0] = 'A';
  assert(pair.apply_caption_details(details, captions));
  assert(!pair.apply_caption_details(details, captions));
  assert(pair.primary == photo(1) && pair.companion == photo(2));

  PhotoSlide single{photo(3)};
  captions.show_location = false;
  assert(single.apply_caption_details(details, captions));
  assert(single.metadata.capture_day == details.capture_day && single.metadata.country == details.country);
  details.city[0] = 'B';
  assert(!single.apply_caption_details(details, captions));
  assert(single.metadata.city == details.city);

  PhotoSlide empty{photo(4)};
  assert(!empty.apply_caption_details({}, captions) && empty.metadata.location_known);
}

int main() {
  test_caption_details();
  PhotoHistory history;
  assert(history.first() == 1 && history.next() == 1);
  assert(history.find(0) == nullptr && history.find(1) == nullptr);

  // Advance well past the old autoplay limit and wrap the ring many times.
  for (SlideIndex slide = 1; slide <= 5'000; ++slide) {
    assert(history.next() == slide);
    history.append({photo(slide), {}});
    assert(history.first() == std::max(SlideIndex{1}, slide - PhotoHistory::capacity + 1));
    assert(history.find(history.first() - 1) == nullptr);
    assert(history.find(history.next()) == nullptr);
    assert(history.find(history.first())->primary == photo(history.first()));
    assert(history.find(slide)->primary == photo(slide));
  }

  assert(history.recently_seen(photo(5'000), 16));
  assert(history.recently_seen(photo(4'985), 16));
  assert(!history.recently_seen(photo(4'984), 16));
  assert(!history.recently_seen(photo(history.first() - 1), 200));
  // A preview removed from Immich can be replaced in place without renumbering.
  *history.find(4'999) = {};
  assert(!history.recently_seen(photo(4'999), 16));
  *history.find(4'999) = {photo(2), photo(3)};
  assert(history.recently_seen(photo(2), 16));
  assert(history.recently_seen(photo(3), 16));
  assert(history.next() == 5'001 && history.find(5'000)->primary == photo(5'000));

  history.start_at(4'000);
  assert(history.first() == 4'000 && history.next() == 4'000);
  assert(history.find(3'999) == nullptr && history.find(4'000) == nullptr);
  assert(!history.recently_seen(photo(5'000), PhotoHistory::capacity));
  history.append({photo(100), {}});
  assert(history.next() == 4'001 && history.find(4'000)->primary == photo(100));
}
