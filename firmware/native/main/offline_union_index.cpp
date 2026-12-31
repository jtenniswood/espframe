#include "offline_union_index.h"

namespace espframe::native {

OfflineUnionIndex::~OfflineUnionIndex() { this->close(); }

OfflineUnionIndex::Result OfflineUnionIndex::begin(const std::atomic<bool> &interrupted) {
  if (this->file_)
    return Result::Error;
  if (interrupted)
    return Result::Interrupted;
  this->file_ = std::fopen(this->path_.c_str(), "w+b");
  if (!this->file_)
    return Result::Error;

  static constexpr std::array<uint8_t, 4096> empty{};
  static_assert(initial_bytes % empty.size() == 0);
  for (uint32_t offset = 0; offset < initial_bytes; offset += empty.size()) {
    if (interrupted) {
      this->close();
      return Result::Interrupted;
    }
    if (std::fwrite(empty.data(), 1, empty.size(), this->file_) != empty.size()) {
      this->close();
      return Result::Error;
    }
  }
  return Result::Added;
}

OfflineUnionIndex::Result OfflineUnionIndex::add(AssetId id, const std::atomic<bool> &interrupted) {
  if (!this->file_ || !id[0])
    return Result::Error;
  if (interrupted)
    return Result::Interrupted;

  uint32_t hash = 2166136261u;
  for (auto &character : id) {
    if (character >= 'A' && character <= 'F')
      character += 'a' - 'A';
    hash = (hash ^ static_cast<uint8_t>(character)) * 16777619u;
  }
  const auto bucket = (hash % bucket_count) * sizeof(uint32_t);
  uint32_t head{};
  if (std::fseek(this->file_, bucket, SEEK_SET) != 0 || std::fread(&head, sizeof(head), 1, this->file_) != 1)
    return Result::Error;

  auto offset = head;
  auto upper = this->end_;
  while (offset && !interrupted) {
    Entry entry{};
    if (offset < initial_bytes || offset >= upper || (offset - initial_bytes) % sizeof(entry) != 0 ||
        std::fseek(this->file_, offset, SEEK_SET) != 0 || std::fread(&entry, sizeof(entry), 1, this->file_) != 1)
      return Result::Error;
    if (entry.id == id)
      return Result::Duplicate;
    upper = offset;
    offset = entry.previous;
  }
  if (interrupted)
    return Result::Interrupted;
  if (this->count_ == OfflineCatalog::max_photos)
    return Result::Full;

  const Entry entry{id, head};
  if (std::fseek(this->file_, this->end_, SEEK_SET) != 0 || std::fwrite(&entry, sizeof(entry), 1, this->file_) != 1 ||
      std::fseek(this->file_, bucket, SEEK_SET) != 0 || std::fwrite(&this->end_, sizeof(this->end_), 1, this->file_) != 1)
    return Result::Error;
  this->end_ += sizeof(entry);
  ++this->count_;
  return Result::Added;
}

void OfflineUnionIndex::close() {
  if (!this->file_)
    return;
  std::fclose(this->file_);
  this->file_ = nullptr;
  std::remove(this->path_.c_str());
  this->end_ = initial_bytes;
  this->count_ = 0;
}

}  // namespace espframe::native
