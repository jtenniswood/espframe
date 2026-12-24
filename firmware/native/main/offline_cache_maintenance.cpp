#include "offline_cache_maintenance.h"
#include "offline_preview_files.h"
#include "offline_union_index.h"

#include "photo_source.h"

#include <algorithm>
#include <charconv>
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <memory>
#include <sys/stat.h>

namespace espframe::native {
namespace {

struct CloseDirectory {
  void operator()(DIR *directory) const { closedir(directory); }
};
using Directory = std::unique_ptr<DIR, CloseDirectory>;

int managed_stat(const std::string &path, struct stat &info) {
#ifdef ESP_PLATFORM
  // FatFs has no symbolic links.
  return stat(path.c_str(), &info);
#else
  return lstat(path.c_str(), &info);
#endif
}

bool is_bucket(std::string_view name) {
  return name.size() == 2 && name.find_first_not_of("0123456789abcdefABCDEF") == name.npos;
}

std::optional<OfflinePhoto> preview_name(std::string_view name, std::string_view bucket) {
  if (name.size() != 57 || name[36] != '-' || !name.ends_with(".IMG") || !name.starts_with(bucket) ||
      !is_immich_id(name.substr(0, 36)))
    return {};
  OfflinePhoto result;
  std::copy_n(name.begin(), 36, result.id.begin());
  const auto revision = name.substr(37, 16);
  const auto end = revision.data() + revision.size();
  const auto parsed = std::from_chars(revision.data(), end, result.revision, 16);
  if (parsed.ec != std::errc{} || parsed.ptr != end)
    return {};
  return result;
}

std::optional<OfflineScope> scope_name(std::string_view name) {
  OfflineScope scope{};
  if (name.size() != scope.size() * 2)
    return {};
  for (size_t i = 0; i < scope.size(); ++i) {
    const auto *begin = name.data() + i * 2;
    const auto parsed = std::from_chars(begin, begin + 2, scope[i], 16);
    if (parsed.ec != std::errc{} || parsed.ptr != begin + 2)
      return {};
  }
  return scope;
}

// Check the exact slots before opening or writing them. A manifest that
// belongs to another scope or a foreign file at one of these paths keeps
// the directory ineligible for automatic reclamation.
bool catalogue_paths(const std::string &path, bool &has_files) {
  for (const auto *name : {"/CATALOG.A", "/CATALOG.B"}) {
    struct stat info{};
    if (managed_stat(path + name, info) == 0) {
      if (!S_ISREG(info.st_mode))
        return false;
      has_files = true;
    } else if (errno != ENOENT) {
      return false;
    }
  }
  return true;
}

bool retire(OfflineCatalog &catalog, bool has_files, const OfflineScope &scope, const std::atomic<bool> &interrupted) {
  if (!has_files)
    return true;
  if (interrupted || ((!catalog.has_snapshot() || catalog.count()) && !(catalog.begin(scope) && catalog.publish())))
    return false;
  return !interrupted && catalog.remove_backup();
}

struct References {
  std::span<uint8_t> bits;
  const std::atomic<bool> &interrupted;

  static uint64_t hash(const OfflinePhoto &photo) {
    uint64_t value = 14695981039346656037ull;
    for (const uint8_t ch : photo.id)
      value = (value ^ ch) * 1099511628211ull;
    for (unsigned shift = 0; shift < 64; shift += 8)
      value = (value ^ static_cast<uint8_t>(photo.revision >> shift)) * 1099511628211ull;
    return value;
  }

  // A Bloom filter bounds memory even for two large catalogues. False
  // positives keep an extra preview and can never delete a referenced one.
  template<typename Apply> bool check(const OfflinePhoto &photo, Apply apply) const {
    auto value = hash(photo);
    const auto step = (value >> 32) | 1;
    for (int i = 0; i < 5; ++i) {
      const auto bit = value % (this->bits.size() * 8);
      if (!apply(this->bits[bit / 8], static_cast<uint8_t>(1u << (bit % 8))))
        return false;
      value += step;
    }
    return true;
  }

  static bool mark(void *context, const OfflinePhoto &photo) {
    auto &references = *static_cast<References *>(context);
    return !references.interrupted && references.check(photo, [](uint8_t &byte, uint8_t mask) {
      byte |= mask;
      return true;
    });
  }

  bool may_contain(const OfflinePhoto &photo) const {
    return this->check(photo, [](uint8_t byte, uint8_t mask) { return (byte & mask) != 0; });
  }
};

}  // namespace

// A small, scope-local marker survives reboots without persisting credentials
// or an Immich pagination cursor. Only consume markers written by this feature.
PendingSync pending_sync(const std::string &directory) {
  const auto path = directory + "/SYNC.PND";
  struct stat info{};
  if (managed_stat(path, info) != 0 || !S_ISREG(info.st_mode) || info.st_size != 8)
    return PendingSync::None;
  char marker[8];
  auto *file = std::fopen(path.c_str(), "rb");
  if (!file)
    return PendingSync::None;
  const auto count = std::fread(marker, 1, sizeof(marker), file);
  std::fclose(file);
  const std::string_view contents{marker, count};
  if (contents == "ESPFSYN1")
    return PendingSync::Immediate;
  return contents == "ESPFSYN2" ? PendingSync::ScreenOff : PendingSync::None;
}

bool set_pending_sync(const std::string &directory, PendingSync mode) {
  const auto current = pending_sync(directory);
  if (current == mode)
    return true;
  const auto path = directory + "/SYNC.PND";
  if (current != PendingSync::None && std::remove(path.c_str()) != 0)
    return false;
  if (mode == PendingSync::None)
    return true;
  const int fd = ::open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
  if (fd < 0)
    return false;
  const auto marker = mode == PendingSync::ScreenOff ? "ESPFSYN2" : "ESPFSYN1";
  const bool saved = ::write(fd, marker, 8) == 8 && fsync(fd) == 0;
  const bool closed = ::close(fd) == 0;
  if (!saved || !closed)
    std::remove(path.c_str());
  return saved && closed;
}

OfflineCleanupResult prune_offline_previews(const std::string &directory, OfflineCatalog &catalog,
                                            std::span<uint8_t> scratch, const std::atomic<bool> &interrupted,
                                            OfflineCatalog *recent, OfflineCleanupMode mode) {
  OfflineCleanupResult result;
  if (scratch.empty() || interrupted)
    return result;
  std::fill(scratch.begin(), scratch.end(), 0);
  References references{scratch, interrupted};
  const bool reclaim_main = mode == OfflineCleanupMode::ReclaimBackups && catalog.has_snapshot();
  const bool reclaim_recent = mode == OfflineCleanupMode::ReclaimBackups && recent && recent->has_snapshot();
  if (!catalog.visit_references(&references, References::mark, !reclaim_main) ||
      (recent && !recent->visit_references(&references, References::mark, !reclaim_recent)) || interrupted)
    return result;
  if ((reclaim_main && !catalog.remove_backup()) || (reclaim_recent && !recent->remove_backup()))
    return result;
  Directory root(opendir(directory.c_str()));
  if (!root)
    return result;
  bool failed = false;
  const auto remove_preview = [&](const std::string &filename) {
    struct stat info{};
    if (managed_stat(filename, info) != 0) {
      failed |= errno != ENOENT;
    } else if (!S_ISREG(info.st_mode) || std::remove(filename.c_str()) != 0) {
      failed = true;
    } else {
      ++result.removed;
      result.reclaimed_bytes += info.st_size;
    }
  };
  // A power cut can leave the last download in the fixed staging file.
  if (!interrupted)
    remove_preview(directory + "/" + OfflinePreviewFiles::staging_name);
  if (!interrupted)
    remove_preview(directory + "/" + OfflineUnionIndex::staging_name);
  const auto next_entry = [&](DIR *directory) {
    errno = 0;
    auto *entry = readdir(directory);
    failed |= !entry && errno != 0;
    return entry;
  };
  for (auto *entry = next_entry(root.get()); entry && !interrupted; entry = next_entry(root.get())) {
    if (!is_bucket(entry->d_name))
      continue;
    std::string bucket(entry->d_name);
    const auto path = directory + "/" + bucket;
    struct stat info{};
    if (managed_stat(path, info) != 0) {
      failed |= errno != ENOENT;
      continue;
    }
    if (!S_ISDIR(info.st_mode))
      continue;
    for (auto &digit : bucket) {
      if (digit >= 'A' && digit <= 'F')
        digit += 'a' - 'A';
    }
    Directory files(opendir(path.c_str()));
    if (!files) {
      failed = true;
      continue;
    }
    for (auto *file = next_entry(files.get()); file && !interrupted; file = next_entry(files.get())) {
      const auto name = preview_name(file->d_name, bucket);
      if (!name || references.may_contain(*name))
        continue;
      remove_preview(path + "/" + file->d_name);
    }
  }
  result.complete = !interrupted && !failed;
  return result;
}

OfflineCleanupResult reclaim_inactive_offline_previews(const std::string &root, const OfflineScope &current,
                                                       const std::atomic<bool> &interrupted) {
  Directory scopes(opendir(root.c_str()));
  if (!scopes || interrupted)
    return {};
  while (!interrupted) {
    errno = 0;
    const auto *entry = readdir(scopes.get());
    if (!entry)
      return {.complete = errno == 0};
    const auto scope = scope_name(entry->d_name);
    if (!scope || *scope == current)
      continue;
    const auto path = root + "/" + entry->d_name;
    const auto recent_path = path + "/RECENT";
    struct stat info{};
    if (managed_stat(path, info) != 0 || !S_ISDIR(info.st_mode))
      continue;
    const auto recent_status = managed_stat(recent_path, info);
    const bool recent_directory = recent_status == 0 ? S_ISDIR(info.st_mode) : errno == ENOENT;
    if (!recent_directory)
      continue;

    bool has_catalogue = false, has_recent = false;
    if (!catalogue_paths(path, has_catalogue) || !catalogue_paths(recent_path, has_recent) ||
        (!has_catalogue && !has_recent))
      continue;
    OfflineCatalog catalogue{path}, recent{recent_path};
    catalogue.open(*scope);
    recent.open(*scope);
    bool found_header = false;
    if ((has_catalogue && !catalogue.files_match_scope(found_header)) ||
        (has_recent && !recent.files_match_scope(found_header)) || !found_header)
      continue;

    // Keep a valid empty snapshot as proof of ownership if the card is
    // removed between retirement and deletion. Empty catalogues also
    // prevent switching back to a selection that was only partly evicted.
    if (!retire(catalogue, has_catalogue, *scope, interrupted) || !retire(recent, has_recent, *scope, interrupted))
      return {};
    std::array<uint8_t, 1> empty_refs{};
    const auto result = prune_offline_previews(path, catalogue, empty_refs, interrupted, &recent);
    if (result.removed || !result.complete)
      return result;
  }
  return {};
}

}  // namespace espframe::native
