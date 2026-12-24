#include "offline_catalog.h"

#include "photo_source.h"

#include <algorithm>
#include <bit>
#include <cerrno>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <unistd.h>
#include <utility>

namespace espframe::native {
namespace {

constexpr std::string_view magic = "EFCAT001";
constexpr size_t header_size = 48;
constexpr size_t entry_size = 192;
constexpr size_t footer_size = 24;
constexpr uint32_t limited_bit = uint32_t{1} << 31;
constexpr int32_t no_capture_day = std::numeric_limits<int32_t>::min();

void put_number(std::span<uint8_t> field, uint64_t value) {
  for (auto &byte : field) {
    byte = static_cast<uint8_t>(value);
    value >>= 8;
  }
}

uint64_t number(std::span<const uint8_t> field) {
  uint64_t result = 0;
  for (auto byte = field.rbegin(); byte != field.rend(); ++byte)
    result = (result << 8) | *byte;
  return result;
}

uint32_t checksum(std::span<const uint8_t> data) {
  uint32_t crc = 0xffffffff;
  for (auto byte : data) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

template<size_t N> bool read(std::FILE *file, std::array<uint8_t, N> &data) {
  return std::fread(data.data(), 1, data.size(), file) == data.size();
}

template<size_t N> bool write(std::FILE *file, const std::array<uint8_t, N> &data) {
  return std::fwrite(data.data(), 1, data.size(), file) == data.size();
}

template<size_t N> void seal(std::array<uint8_t, N> &data) {
  const auto bytes = std::span{data};
  put_number(bytes.template last<4>(), checksum(bytes.template first<N - 4>()));
}

template<size_t N> bool sealed(const std::array<uint8_t, N> &data) {
  const auto bytes = std::span{data};
  return checksum(bytes.template first<N - 4>()) == number(bytes.template last<4>());
}

bool read_header(std::FILE *file, std::array<uint8_t, header_size> &header) {
  return read(file, header) && sealed(header) && std::equal(magic.begin(), magic.end(), header.begin());
}

bool valid_photo(const OfflinePhoto &photo) {
  return photo.id.back() == '\0' && is_immich_id({photo.id.data(), photo.id.size() - 1}) &&
         photo.bytes > 0 && photo.bytes <= OfflineCatalog::max_preview_bytes &&
         photo.orientation <= PhotoOrientation::Landscape &&
         photo.metadata.city.back() == '\0' && photo.metadata.country.back() == '\0';
}

std::array<uint8_t, entry_size> encode(const OfflinePhoto &photo) {
  std::array<uint8_t, entry_size> record{};
  const auto bytes = std::span{record};
  std::copy_n(photo.id.begin(), 36, record.begin());
  put_number(bytes.subspan<36, 8>(), photo.revision);
  put_number(bytes.subspan<44, 4>(), photo.bytes);
  const auto day = photo.metadata.capture_day
                       ? static_cast<int32_t>(photo.metadata.capture_day->time_since_epoch().count())
                       : no_capture_day;
  put_number(bytes.subspan<48, 4>(), std::bit_cast<uint32_t>(day));
  record[52] = static_cast<uint8_t>(photo.orientation);
  record[53] = photo.metadata.location_known;
  std::memcpy(record.data() + 54, photo.metadata.city.data(), photo.metadata.city.size());
  std::memcpy(record.data() + 119, photo.metadata.country.data(), photo.metadata.country.size());
  seal(record);
  return record;
}

std::optional<OfflinePhoto> decode(const std::array<uint8_t, entry_size> &record) {
  if (!sealed(record))
    return {};
  OfflinePhoto photo;
  const auto bytes = std::span{record};
  std::memcpy(photo.id.data(), record.data(), 36);
  photo.revision = number(bytes.subspan<36, 8>());
  photo.bytes = number(bytes.subspan<44, 4>());
  const auto day = std::bit_cast<int32_t>(static_cast<uint32_t>(number(bytes.subspan<48, 4>())));
  if (day != no_capture_day)
    photo.metadata.capture_day = std::chrono::sys_days{std::chrono::days{day}};
  photo.orientation = static_cast<PhotoOrientation>(record[52]);
  photo.metadata.location_known = record[53] != 0;
  std::memcpy(photo.metadata.city.data(), record.data() + 54, photo.metadata.city.size());
  std::memcpy(photo.metadata.country.data(), record.data() + 119, photo.metadata.country.size());
  if (!valid_photo(photo))
    return {};
  return photo;
}

}  // namespace

uint64_t OfflineCatalog::snapshot_bytes(uint32_t count) {
  return header_size + static_cast<uint64_t>(count) * entry_size + footer_size;
}

OfflineCatalog::OfflineCatalog(std::string directory) : directory_(std::move(directory)) {}

OfflineCatalog::~OfflineCatalog() { this->close(); }

std::string OfflineCatalog::path_(int slot) const {
  return this->directory_ + (slot == 0 ? "/CATALOG.A" : "/CATALOG.B");
}

std::optional<OfflineCatalog::Snapshot> OfflineCatalog::inspect_(std::FILE *file) {
  std::array<uint8_t, header_size> header;
  if (!read_header(file, header))
    return {};

  std::array<uint8_t, footer_size> footer;
  if (std::fseek(file, -static_cast<long>(footer_size), SEEK_END) != 0 ||
      !read(file, footer) || !sealed(footer))
    return {};

  Snapshot snapshot;
  std::copy_n(header.begin() + magic.size(), snapshot.scope.size(), snapshot.scope.begin());
  snapshot.generation = number(std::span{header}.subspan<40, 4>());
  const auto fields = std::span{footer};
  const auto count = static_cast<uint32_t>(number(fields.subspan<4, 4>()));
  snapshot.count = count & ~limited_bit;
  snapshot.limited = (count & limited_bit) != 0;
  snapshot.bytes = number(fields.subspan<8, 8>());
  snapshot.completed_minute = number(fields.subspan<16, 4>());
  const auto expected_size = snapshot_bytes(snapshot.count);
  if (snapshot.generation == 0 || snapshot.generation != number(fields.first<4>()) ||
      snapshot.count > max_photos || snapshot.bytes > static_cast<uint64_t>(snapshot.count) * max_preview_bytes ||
      std::ftell(file) != static_cast<long>(expected_size))
    return {};
  return snapshot;
}

void OfflineCatalog::open(const OfflineScope &scope) {
  this->close();
  this->scope_ = scope;
  for (int slot = 0; slot < 2; ++slot) {
    auto *file = std::fopen(this->path_(slot).c_str(), "rb");
    if (!file)
      continue;
    const auto snapshot = inspect_(file);
    if (!snapshot || snapshot->generation <= this->published_.generation) {
      std::fclose(file);
      continue;
    }
    if (this->active_)
      std::fclose(this->active_);
    this->active_ = file;
    this->active_slot_ = slot;
    this->published_ = *snapshot;
  }
}

void OfflineCatalog::close() {
  this->cancel();
  if (this->active_)
    std::fclose(this->active_);
  this->active_ = nullptr;
  this->next_record_ = max_photos;
  this->active_slot_ = -1;
  this->published_ = {};
}

bool OfflineCatalog::has_snapshot() const {
  return this->published_.generation && this->published_.scope == this->scope_;
}

uint32_t OfflineCatalog::count() const {
  return this->has_snapshot() ? this->published_.count : 0;
}

uint64_t OfflineCatalog::bytes() const {
  return this->has_snapshot() ? this->published_.bytes : 0;
}

uint32_t OfflineCatalog::completed_minute() const {
  return this->has_snapshot() ? this->published_.completed_minute : 0;
}

bool OfflineCatalog::limited() const {
  return this->has_snapshot() && this->published_.limited;
}

bool OfflineCatalog::files_match_scope(bool &found_header) const {
  for (int slot = 0; slot < 2; ++slot) {
    auto *file = std::fopen(this->path_(slot).c_str(), "rb");
    if (!file) {
      if (errno != ENOENT)
        return false;
      continue;
    }
    std::array<uint8_t, header_size> header;
    // A zero-length staging slot can be left by an interrupted write.
    const auto first = std::fgetc(file);
    const bool empty = first == EOF && std::feof(file) && !std::ferror(file);
    const bool matches = first != EOF && std::fseek(file, 0, SEEK_SET) == 0 && read_header(file, header) &&
                         std::equal(this->scope_.begin(), this->scope_.end(), header.begin() + magic.size());
    if (std::fclose(file) != 0 || (!empty && !matches))
      return false;
    found_header |= matches;
  }
  return true;
}

std::optional<OfflinePhoto> OfflineCatalog::photo(uint32_t index) {
  if (index >= this->count())
    return {};
  const auto offset = header_size + static_cast<long>(index) * entry_size;
  std::array<uint8_t, entry_size> record;
  // Keep stdio's read-ahead for scans and forward playback. A short
  // read leaves the position uncertain, so even a retry must seek.
  if ((index != this->next_record_ && std::fseek(this->active_, offset, SEEK_SET) != 0) ||
      !read(this->active_, record)) {
    this->next_record_ = max_photos;
    return {};
  }
  this->next_record_ = index + 1;
  return decode(record);
}

bool OfflineCatalog::visit_references(void *context, Visitor visitor, bool include_backup) {
  if (this->writing_ || (!include_backup && !this->has_snapshot()))
    return false;
  const auto close_file = [](std::FILE *file) { std::fclose(file); };
  for (int slot = 0; slot < 2; ++slot) {
    if (!include_backup && slot != this->active_slot_)
      continue;
    std::unique_ptr<std::FILE, decltype(close_file)> file(std::fopen(this->path_(slot).c_str(), "rb"), close_file);
    if (!file) {
      if (slot == this->active_slot_ || errno != ENOENT)
        return false;
      continue;
    }
    errno = 0;
    const auto snapshot = inspect_(file.get());
    if (!snapshot) {
      if (slot == this->active_slot_ || std::ferror(file.get()) || errno != 0)
        return false;
      continue;
    }
    if (snapshot->scope != this->scope_)
      return false;
    if (std::fseek(file.get(), header_size, SEEK_SET) != 0)
      return false;
    std::array<uint8_t, entry_size> record;
    for (uint32_t index = 0; index < snapshot->count; ++index) {
      if (!read(file.get(), record))
        return false;
      const auto photo = decode(record);
      if (!photo || !visitor(context, *photo))
        return false;
    }
  }
  return true;
}

bool OfflineCatalog::begin(const OfflineScope &scope) {
  if (this->writing_ || this->published_.generation == std::numeric_limits<uint32_t>::max())
    return false;
  this->writing_ = std::fopen(this->path_(this->active_slot_ == 0 ? 1 : 0).c_str(), "wb");
  if (!this->writing_)
    return false;
  this->write_failed_ = false;
  this->pending_ = {scope, this->published_.generation + 1};
  std::array<uint8_t, header_size> header{};
  std::copy(magic.begin(), magic.end(), header.begin());
  std::copy(scope.begin(), scope.end(), header.begin() + magic.size());
  put_number(std::span{header}.subspan<40, 4>(), this->pending_.generation);
  seal(header);
  if (write(this->writing_, header))
    return true;
  this->cancel();
  return false;
}

bool OfflineCatalog::append(const OfflinePhoto &photo) {
  if (!this->writing_ || this->write_failed_ || this->pending_.count >= max_photos || !valid_photo(photo))
    return false;
  this->write_failed_ = !write(this->writing_, encode(photo));
  if (this->write_failed_)
    return false;
  ++this->pending_.count;
  this->pending_.bytes += photo.bytes;
  return true;
}

bool OfflineCatalog::publish(uint32_t completed_minute, bool limited) {
  if (!this->writing_)
    return false;
  std::array<uint8_t, footer_size> footer{};
  const auto bytes = std::span{footer};
  put_number(bytes.first<4>(), this->pending_.generation);
  put_number(bytes.subspan<4, 4>(), this->pending_.count | (limited ? limited_bit : 0));
  put_number(bytes.subspan<8, 8>(), this->pending_.bytes);
  put_number(bytes.subspan<16, 4>(), completed_minute);
  seal(footer);

  const auto path = this->path_(this->active_slot_ == 0 ? 1 : 0);
  const bool synced = !this->write_failed_ && write(this->writing_, footer) &&
                      std::fflush(this->writing_) == 0 && fsync(fileno(this->writing_)) == 0;
  const bool closed = std::fclose(this->writing_) == 0;
  this->writing_ = nullptr;
  if (!synced || !closed) {
    std::remove(path.c_str());
    return false;
  }

  const auto scope = this->pending_.scope;
  const auto generation = this->pending_.generation;
  // Verify before retiring the currently open snapshot. A transient read
  // failure here must leave playback on its previous catalogue.
  auto *file = std::fopen(path.c_str(), "rb");
  if (!file)
    return false;
  const auto verified = inspect_(file);
  if (!verified || verified->generation != generation || verified->scope != scope) {
    std::fclose(file);
    return false;
  }
  if (this->active_)
    std::fclose(this->active_);
  this->active_ = file;
  this->active_slot_ = this->active_slot_ == 0 ? 1 : 0;
  this->next_record_ = max_photos;
  this->published_ = *verified;
  this->scope_ = scope;
  return true;
}

bool OfflineCatalog::remove_backup() {
  if (!this->has_snapshot() || this->writing_)
    return false;
  const auto path = this->path_(this->active_slot_ == 0 ? 1 : 0);
  return std::remove(path.c_str()) == 0 || errno == ENOENT;
}

void OfflineCatalog::cancel() {
  if (this->writing_) {
    std::fclose(this->writing_);
    this->writing_ = nullptr;
  }
  this->write_failed_ = false;
}

}  // namespace espframe::native
