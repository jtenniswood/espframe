#pragma once

#include "immich_selection.h"

namespace espframe::native {

// Views stay valid for the lifetime of the response buffer. Keep only
// the traversal state and decode individual assets as they are needed.
class ImmichMemoryReader {
 public:
  explicit ImmichMemoryReader(std::string_view json);
  std::optional<std::string_view> next();
  bool valid() const { return this->valid_; }

 private:
  struct Array {
    std::string_view input;
    bool done{true};
  };

  bool open_(Array &array, std::string_view input);
  std::string_view next_(Array &array);

  Array groups_;
  Array assets_;
  bool valid_{};
};

std::optional<ImmichPhoto> parse_memory_asset(std::string_view asset);

// The fetch buffer belongs to the photo worker. Decode only individual assets
// so a large Memory never requires a second full JSON document in RAM.
std::optional<std::vector<ImmichPhoto>> parse_memories(std::string_view json, size_t limit,
                                                     PhotoOrientation orientation = PhotoOrientation::Any);

}  // namespace espframe::native
