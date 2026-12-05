#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace esphome::espframe {

// Legacy Immich only exposes shared-album photos through metadata paging.
// Keep independent cursors when the filter rotates between albums or scopes.
class EPaperAlbumPages {
 public:
  void clear() { this->pages_.clear(); }

  uint32_t page_for(const std::string &scope) const {
    for (const auto &entry : this->pages_) {
      if (entry.scope == scope) return entry.page;
    }
    return 1;
  }

  void advance(const std::string &scope, uint32_t requested_page, bool full_page) {
    auto previous = std::find_if(this->pages_.begin(), this->pages_.end(),
                                 [&](const Entry &entry) { return entry.scope == scope; });
    if (previous != this->pages_.end()) this->pages_.erase(previous);
    if (!full_page) return;
    if (this->pages_.size() == 12) this->pages_.erase(this->pages_.begin());
    this->pages_.push_back({scope, requested_page + 1});
  }

 private:
  struct Entry {
    std::string scope;
    uint32_t page;
  };

  std::vector<Entry> pages_;
};

}  // namespace esphome::espframe
