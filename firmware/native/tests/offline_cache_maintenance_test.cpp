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
  const auto marker = directory / "SYNC.PND";
  const auto path = directory.string();
  assert(pending_sync(path) == PendingSync::None);
  assert(set_pending_sync(path, PendingSync::ScreenOff));
  assert(pending_sync(path) == PendingSync::ScreenOff);
  assert(set_pending_sync(path, PendingSync::Immediate));
  assert(pending_sync(path) == PendingSync::Immediate);
  assert(set_pending_sync(path, PendingSync::None) && !fs::exists(marker));
  std::ofstream(marker) << "unrelated";
  assert(!set_pending_sync(path, PendingSync::Immediate));
  assert(set_pending_sync(path, PendingSync::None) && fs::file_size(marker) == 9);
  fs::remove(marker);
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

  const auto cache_root = directory / "ESPFRAME";
  const auto scope_path = [&cache_root](char digit) {
    return cache_root / (std::string{"0"} + digit + std::string(62, '0'));
  };
  const auto active_scope_path = scope_path('1');
  const auto inactive_scope_path = scope_path('2');
  const auto foreign_scope_path = scope_path('3');
  const auto incompatible_path = scope_path('4');
  const auto former_path = scope_path('5');
  const auto mixed_path = scope_path('6');
  const auto unconfirmed_path = scope_path('7');
  const auto partial_path = scope_path('8');
  const auto place = [&](const fs::path &path, const OfflineScope &scope, bool with_preview = true,
                         bool publish_catalogue = true, bool recent_only = false) {
    const auto catalogue_path = recent_only ? path / "RECENT" : path;
    assert(fs::create_directories(catalogue_path));
    OfflineCatalog catalogue{catalogue_path.string()};
    OfflinePreviewFiles previews{path.string()};
    catalogue.open(scope);
    if (with_preview)
      assert(previews.begin(preview) && previews.write(bytes) && previews.finish() == bytes.size());
    if (publish_catalogue) {
      assert(catalogue.begin(scope));
      if (with_preview)
        assert(catalogue.append(preview));
      assert(catalogue.publish());
    }
  };
  place(active_scope_path, scope);
  place(inactive_scope_path, OfflineScope{2}, true, true, true);
  place(foreign_scope_path, OfflineScope{3}, true, false);
  place(incompatible_path, OfflineScope{8});
  place(former_path, OfflineScope{5}, true, false);
  // A restart after retirement can see empty manifests and orphan previews.
  OfflineCatalog retired{former_path.string()};
  retired.open(OfflineScope{5});
  assert(retired.begin(OfflineScope{5}) && retired.publish());
  retired.close();
  place(mixed_path, OfflineScope{6});
  std::ofstream(mixed_path / "CATALOG.B") << "Foreign file at a reserved filename";
  place(unconfirmed_path, OfflineScope{7});
  fs::rename(unconfirmed_path / "03", unconfirmed_path / "moved");
  fs::create_directory_symlink(active_scope_path / "03", unconfirmed_path / "03");
  fs::create_directory_symlink(active_scope_path, scope_path('9'));
  place(partial_path, OfflineScope{8});
  fs::resize_file(partial_path / "CATALOG.A", OfflineCatalog::snapshot_bytes(0));
  const auto bystander = inactive_scope_path / "03/keep.jpg";
  std::ofstream(bystander) << "User file";

  const auto reclaim = [&] { return reclaim_inactive_offline_previews(cache_root.string(), scope, interrupted); };
  interrupted = true;
  assert(!reclaim().complete && OfflinePreviewFiles(inactive_scope_path.string()).size(preview) == bytes.size());
  interrupted = false;
  const auto first_eviction = reclaim();
  const auto next_eviction = reclaim();
  const auto final_eviction = reclaim();
  assert(first_eviction.complete && first_eviction.removed == 1 && first_eviction.reclaimed_bytes == bytes.size());
  assert(next_eviction.complete && next_eviction.removed == 1 && next_eviction.reclaimed_bytes == bytes.size());
  assert(final_eviction.complete && final_eviction.removed == 1 && final_eviction.reclaimed_bytes == bytes.size());
  const auto finished = reclaim();
  assert(finished.complete && finished.removed == 0);

  OfflineCatalog recent_evicted{(inactive_scope_path / "RECENT").string()};
  recent_evicted.open(OfflineScope{2});
  assert(recent_evicted.has_snapshot() && recent_evicted.count() == 0);
  assert(fs::exists(bystander) && fs::exists(mixed_path / "CATALOG.B"));
  for (const auto &path : {active_scope_path, foreign_scope_path, incompatible_path, mixed_path})
    assert(OfflinePreviewFiles(path.string()).size(preview) == bytes.size());
  assert(fs::is_symlink(unconfirmed_path / "03") && fs::exists(unconfirmed_path / "moved"));
  recent_evicted.close();
  fs::remove_all(directory);
}
