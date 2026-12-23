#include "offline_cache_maintenance.h"
#include "offline_preview_files.h"
#include "offline_union_index.h"

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>

using namespace espframe::native;

int main() {
  namespace fs = std::filesystem;
  const auto directory = fs::temp_directory_path() / ("espframe-prune-" +
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  assert(fs::create_directory(directory));
  OfflineCatalog catalog{directory.string()};
  OfflinePreviewFiles files{directory.string()};
  OfflinePhoto preview{.id{"03a5276c-f5d1-49db-b3b3-3c6036c5b1c5"}, .revision = 4, .bytes = 5};
  const std::array<uint8_t, 5> bytes{1, 2, 3, 4, 5};
  const OfflineScope scope{1};
  catalog.open(scope);
  const auto add = [&](OfflinePhoto photo) {
    assert(files.begin(photo) && files.write(bytes) && files.finish() == bytes.size());
  };
  add(preview);
  assert(catalog.begin(scope) && catalog.append(preview) && catalog.publish());

  auto replacement = preview;
  ++replacement.revision;
  add(replacement);
  assert(catalog.begin(scope) && catalog.append(replacement) && catalog.publish());

  auto orphan = replacement;
  ++orphan.revision;
  add(orphan);
  std::string other = (directory / "03/holiday.jpg").string();
  std::ofstream(other) << "User file";
  std::array<uint8_t, 4096> scratch{};
  std::atomic<bool> interrupted = true;
  const auto prune = [&] { return prune_offline_previews(directory.string(), catalog, scratch, interrupted); };
  assert(!prune().complete && files.size(orphan) == bytes.size());
  interrupted = false;

  // The newest catalogue and its predecessor both remain playable.
  const auto cleaned = prune();
  assert(cleaned.complete && cleaned.removed == 1 && cleaned.reclaimed_bytes == bytes.size());
  assert(files.size(orphan) == 0 && files.size(preview) == bytes.size() && files.size(replacement) == bytes.size());
  assert(fs::exists(other));
  assert(catalog.begin(scope) && catalog.append(replacement) && catalog.publish());
  assert(prune().removed == 1 && files.size(preview) == 0);
  assert(files.size(replacement) == bytes.size());

  catalog.open(OfflineScope{2});
  assert(!prune().complete && files.size(replacement) == bytes.size());

  // A preview collected during playback is protected independently of the
  // synchronized album and still survives opening its on-card catalogue.
  const auto recent_path = directory / "RECENT";
  assert(fs::create_directory(recent_path));
  OfflineCatalog recent{recent_path.string()};
  recent.open(scope);
  add(orphan);
  assert(recent.begin(scope) && recent.append(orphan) && recent.publish());
  recent.open(scope);
  catalog.open(scope);
  assert(prune_offline_previews(directory.string(), catalog, scratch, interrupted, &recent).complete);
  assert(files.size(orphan) == bytes.size());
  assert(catalog.begin(scope) && catalog.publish() && catalog.remove_backup());
  assert(prune_offline_previews(directory.string(), catalog, scratch, interrupted, &recent).removed == 1);
  assert(files.size(replacement) == 0 && files.size(orphan) == bytes.size() && fs::exists(other));
  recent.close();
  catalog.close();

  // The first refresh can fill the card before it publishes a catalogue.
  const auto first_path = directory / "first-refresh";
  assert(fs::create_directory(first_path));
  OfflineCatalog first{first_path.string()};
  OfflinePreviewFiles first_files{first_path.string()};
  first.open(scope);
  assert(first.begin(scope));
  assert(first_files.begin(preview) && first_files.write(bytes) && first_files.finish() == bytes.size());
  assert(first.append(preview));
  assert(!prune_offline_previews(first_path.string(), first, scratch, interrupted).complete);
  assert(first_files.size(preview) == bytes.size());
  first.close();
  const auto staging = first_path / OfflinePreviewFiles::staging_name;
  std::ofstream(staging) << "Partial";
  const auto seen = first_path / OfflineUnionIndex::staging_name;
  std::ofstream(seen) << "Index";
  first.open(scope);
  assert(!first.has_snapshot());
  const auto recovered = prune_offline_previews(first_path.string(), first, scratch, interrupted);
  assert(recovered.complete && recovered.removed == 3 && recovered.reclaimed_bytes == bytes.size() + 12);
  assert(first_files.size(preview) == 0 && !fs::exists(staging) && !fs::exists(seen));
  assert(first.begin(scope) && first_files.begin(preview) && first_files.write(bytes));
  assert(first_files.finish() == bytes.size() && first.append(preview) && first.publish());

  auto newest = preview;
  ++newest.revision;
  assert(first_files.begin(newest) && first_files.write(bytes) && first_files.finish() == bytes.size());
  assert(first.begin(scope) && first.append(newest) && first.publish());
  const auto pressure = [&] {
    return prune_offline_previews(first_path.string(), first, scratch, interrupted, nullptr,
                                  OfflineCleanupMode::ReclaimBackups);
  };
  interrupted = true;
  assert(!pressure().complete && first_files.size(preview) == bytes.size());
  interrupted = false;
  // The active header and footer still validate, but an unreadable record
  // must leave the recovery catalogue and its previews in place.
  const auto active_path = first_path / "CATALOG.B";
  const auto record_offset = static_cast<std::streamoff>(OfflineCatalog::snapshot_bytes(0));
  char original{};
  {
    std::fstream active(active_path, std::ios::in | std::ios::out | std::ios::binary);
    active.seekg(record_offset);
    active.get(original);
    active.seekp(record_offset);
    active.put(original ^ 1);
    assert(active);
  }
  assert(!pressure().complete && first_files.size(preview) == bytes.size());
  {
    std::fstream active(active_path, std::ios::in | std::ios::out | std::ios::binary);
    active.seekp(record_offset);
    active.put(original);
    assert(active);
  }
  assert(pressure().complete && first_files.size(preview) == 0 && first_files.size(newest) == bytes.size());
  first.open(scope);
  assert(first.count() == 1 && first.photo(0)->revision == newest.revision);
  first.close();
  fs::remove_all(directory);
}
