#include "offline_catalog.h"

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using namespace espframe::native;

int main() {
  namespace fs = std::filesystem;
  const auto directory = fs::temp_directory_path() / ("espframe-catalog-" +
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  assert(fs::create_directory(directory));
  const auto first = directory / "CATALOG.A";
  const auto second = directory / "CATALOG.B";

  OfflineScope album{1};
  OfflineScope other_album{2};
  OfflinePhoto original{
      .id{"03a5276c-f5d1-49db-b3b3-3c6036c5b1c5"},
      .metadata{.capture_day = std::chrono::sys_days{std::chrono::year{2026}/1/4},
                .city{"Bristol"}, .country{"United Kingdom"}, .location_known = true},
      .orientation = PhotoOrientation::Landscape,
      .revision = 45,
      .bytes = 256'000,
  };
  OfflinePhoto updated = original;
  updated.revision = 46;
  updated.bytes = 240'000;
  OfflineCatalog catalog{directory.string()};
  catalog.open(album);
  assert(catalog.count() == 0 && !catalog.photo(0));
  assert(catalog.begin(album));
  assert(catalog.append(original));
  assert(catalog.count() == 0);
  assert(catalog.publish(29'947'920));

  catalog.open(album);
  assert(catalog.completed_minute() == 29'947'920);
  assert(catalog.count() == 1 && catalog.bytes() == original.bytes);
  const auto photo = catalog.photo(0);
  assert(photo && photo->id == original.id && photo->orientation == PhotoOrientation::Landscape);
  assert(photo->metadata.capture_day == original.metadata.capture_day);
  assert(photo->metadata.city == original.metadata.city && photo->metadata.country == original.metadata.country);
  assert(photo->metadata.location_known);
  assert(photo->revision == original.revision && photo->bytes == original.bytes);

  // Power loss between writing the next catalogue and its final commit record.
  assert(catalog.begin(album) && catalog.append(updated));
  assert(catalog.photo(0)->revision == original.revision);
  catalog.close();
  assert(fs::exists(second));
  catalog.open(album);
  assert(catalog.photo(0)->revision == original.revision);

  assert(catalog.begin(album) && catalog.append(updated) && catalog.publish());
  assert(catalog.photo(0)->revision == updated.revision);
  assert(catalog.bytes() == updated.bytes);
  catalog.close();
  // Corrupt the newest footer as if the last sector was torn.
  fs::resize_file(second, fs::file_size(second) - 5);
  catalog.open(album);
  assert(catalog.photo(0)->revision == original.revision);

  catalog.open(other_album);
  assert(catalog.count() == 0 && !catalog.photo(0) && catalog.bytes() == 0);
  assert(catalog.begin(other_album) && catalog.append(updated) && catalog.publish());
  assert(catalog.count() == 1);
  catalog.open(album);
  assert(catalog.count() == 0);
  catalog.open(other_album);
  assert(catalog.photo(0)->revision == updated.revision);

  // A damaged record in an otherwise usable catalogue is skipped.
  catalog.close();
  std::fstream damaged(second, std::ios::in | std::ios::out | std::ios::binary);
  damaged.seekp(48);
  damaged.put('F');
  damaged.close();
  catalog.open(other_album);
  assert(catalog.count() == 1 && !catalog.photo(0));

  // Publish an empty album after the server confirms all photos were removed.
  assert(catalog.begin(other_album));
  auto malformed = original;
  malformed.id[0] = '/';
  assert(!catalog.append(malformed));
  assert(catalog.publish());
  catalog.open(other_album);
  assert(catalog.count() == 0 && catalog.bytes() == 0);
  assert(fs::exists(first));

  // Alternate scans and jumps, then replace the file mid-scan. The
  // next ordinal may match, but the new handle starts at its footer.
  assert(catalog.begin(other_album));
  for (uint64_t revision = 1; revision <= 64; ++revision) {
    updated.revision = revision;
    assert(catalog.append(updated));
  }
  assert(catalog.publish());
  for (uint32_t index : {0, 1, 2, 32, 33, 63, 0, 0, 1})
    assert(catalog.photo(index)->revision == index + 1);
  catalog.open(other_album);
  assert(catalog.photo(2)->revision == 3);
  assert(catalog.photo(0)->revision == 1);
  assert(catalog.begin(other_album) && catalog.append(updated) && catalog.append(original));
  assert(catalog.publish());
  assert(catalog.photo(1)->revision == original.revision);

  catalog.close();
  fs::remove_all(directory);
}
