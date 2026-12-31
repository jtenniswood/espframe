#pragma once

#include "offline_catalog.h"

#include <string_view>

namespace espframe::native {

bool make_offline_scope(std::string_view url, std::string_view key, std::string_view selection,
                        uint32_t reset_epoch, uint32_t access_epoch, OfflineScope &scope);

// This state lives in frame storage, so ejection of the SD card cannot
// erase a revocation. The worker releases it when changing credentials.
class OfflineAccess {
 public:
  bool load(std::string_view url, std::string_view key, uint32_t reset_epoch);
  bool blocked() const { return (this->sequence_ & 1) != 0; }
  uint32_t epoch() const { return this->sequence_ / 2 + static_cast<uint32_t>(this->blocked()); }
  bool observe(bool revoked);

 private:
  OfflineScope identity_{};
  std::array<char, 16> storage_key_{};
  uint32_t sequence_{};
  uint32_t saved_sequence_{};
  bool loaded_{};
};

}  // namespace espframe::native
