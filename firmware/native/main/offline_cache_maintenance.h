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

// Preserve all references from both catalogues. The caller provides bounded
// scratch space and retries maintenance after a display interrupt or I/O error.
OfflineCleanupResult prune_offline_previews(const std::string &directory, OfflineCatalog &catalog,
                                            std::span<uint8_t> scratch, const std::atomic<bool> &interrupted,
                                            OfflineCatalog *recent = nullptr);

}  // namespace espframe::native
