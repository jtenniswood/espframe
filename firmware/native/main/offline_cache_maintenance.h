#pragma once

#include "offline_catalog.h"

#include <atomic>
#include <span>

namespace espframe::native {

struct OfflineCleanupResult {
  uint32_t removed{};
  uint64_t reclaimed_bytes{};
  bool complete{};
};

enum class OfflineCleanupMode { PreserveBackups, ReclaimBackups };

// Preserve the active catalogues and usually their backups. Only retire
// a backup under space pressure, after verifying the active catalogue.
// Retry maintenance after a display interrupt or I/O error.
OfflineCleanupResult prune_offline_previews(const std::string &directory, OfflineCatalog &catalog,
                                            std::span<uint8_t> scratch, const std::atomic<bool> &interrupted,
                                            OfflineCatalog *recent = nullptr,
                                            OfflineCleanupMode mode = OfflineCleanupMode::PreserveBackups);

}  // namespace espframe::native
