#include "offline_cache_maintenance.h"

#include "photo_source.h"

#include <algorithm>
#include <charconv>
#include <dirent.h>
#include <memory>
#include <sys/stat.h>

namespace espframe::native {
namespace {

struct CloseDirectory {
  void operator()(DIR *directory) const { closedir(directory); }
};
using Directory = std::unique_ptr<DIR, CloseDirectory>;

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

OfflineCleanupResult prune_offline_previews(const std::string &directory, OfflineCatalog &catalog,
                                            std::span<uint8_t> scratch, const std::atomic<bool> &interrupted,
                                            OfflineCatalog *recent) {
  OfflineCleanupResult result;
  if (scratch.empty() || interrupted)
    return result;
  std::fill(scratch.begin(), scratch.end(), 0);
  References references{scratch, interrupted};
  if ((!catalog.has_snapshot() && (!recent || !recent->has_snapshot())) ||
      (catalog.has_snapshot() && !catalog.visit_references(&references, References::mark)) ||
      (recent && recent->has_snapshot() && !recent->visit_references(&references, References::mark)))
    return result;
  Directory root(opendir(directory.c_str()));
  if (!root)
    return result;
  bool failed = false;
  for (auto *entry = readdir(root.get()); entry && !interrupted; entry = readdir(root.get())) {
    if (!is_bucket(entry->d_name))
      continue;
    std::string bucket(entry->d_name);
    const auto path = directory + "/" + bucket;
    for (auto &digit : bucket) {
      if (digit >= 'A' && digit <= 'F')
        digit += 'a' - 'A';
    }
    Directory files(opendir(path.c_str()));
    if (!files) {
      failed = true;
      continue;
    }
    for (auto *file = readdir(files.get()); file && !interrupted; file = readdir(files.get())) {
      const auto name = preview_name(file->d_name, bucket);
      if (!name || references.may_contain(*name))
        continue;
      const auto filename = path + "/" + file->d_name;
      struct stat info{};
      if (stat(filename.c_str(), &info) != 0 || !S_ISREG(info.st_mode) || std::remove(filename.c_str()) != 0) {
        failed = true;
        continue;
      }
      ++result.removed;
      result.reclaimed_bytes += info.st_size;
    }
  }
  result.complete = !interrupted && !failed;
  return result;
}

}  // namespace espframe::native
