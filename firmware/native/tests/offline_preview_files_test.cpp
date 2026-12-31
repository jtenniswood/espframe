#include "offline_preview_files.h"

#include <array>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using namespace espframe::native;

int main() {
  namespace fs = std::filesystem;
  const auto path = fs::temp_directory_path() / ("espframe-previews-" +
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  assert(fs::create_directory(path));

  OfflinePreviewFiles files{path.string()};
  OfflinePhoto photo{.id{"03a5276c-f5d1-49db-b3b3-3c6036c5b1c5"}, .revision = 3, .bytes = 6};
  const std::array<uint8_t, 6> preview{0xff, 0xd8, 42, 9, 0xff, 0xd9};
  std::array<uint8_t, 6> read{};
  assert(files.size(photo) == 0 && files.read(photo, read) == 0);

  assert(files.begin(photo));
  assert(files.write(std::span{preview}.first<3>()));
  assert(files.size(photo) == 0);
  files.cancel();
  assert(files.size(photo) == 0 && !fs::exists(path / "STAGING.TMP"));

  assert(files.begin(photo, 5));
  assert(!files.write(preview));
  assert(files.finish() == 0);
  assert(files.read(photo, read) == 0);

  // A dead transfer left a partial temporary file. The next transfer reuses
  // the staging path and readers still see only the completed preview.
  std::ofstream(path / "STAGING.TMP", std::ios::binary) << "interrupted";
  assert(files.begin(photo));
  assert(files.write(std::span{preview}.first<3>()));
  assert(files.write(std::span{preview}.last<3>()));
  assert(files.finish() == preview.size());
  assert(files.read(photo, read) == preview.size() && read == preview);
  assert(files.read(photo, std::span{read}.first<2>()) == 0);

  // A refresh can stage a changed preview without overwriting its predecessor.
  auto replacement = photo;
  ++replacement.revision;
  assert(files.begin(replacement));
  assert(files.write(preview));
  assert(files.finish() == preview.size());
  assert(files.read(photo, read) == preview.size());
  assert(files.read(replacement, read) == preview.size());
  assert(!files.begin(photo));

  // Reusing a verified bucket never permits overwriting a preview.
  // A missing directory during publication invalidates the cached check.
  auto other = photo;
  other.id[0] = other.id[1] = 'f';
  std::ofstream(path / "ff") << "unrelated";
  assert(!files.begin(other) && fs::is_regular_file(path / "ff"));
  fs::remove(path / "ff");
  assert(files.begin(other) && files.write(preview));
  assert(fs::remove(path / "ff"));
  assert(files.finish() == 0 && !fs::exists(path / "STAGING.TMP"));
  assert(files.begin(other) && files.write(preview) && files.finish() == preview.size());
  assert(!files.begin(other) && files.read(other, read) == preview.size());
  assert(files.read(photo, read) == preview.size());

  photo.bytes = 2;
  assert(files.read(photo, read) == 0);
  photo.id[0] = '/';
  assert(!files.begin(photo) && files.size(photo) == 0);
  fs::remove_all(path);
}
