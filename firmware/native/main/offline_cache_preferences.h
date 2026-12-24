#pragma once

#include "capture_date.h"
#include "offline_sync_schedule.h"

#include <atomic>

namespace espframe::native {

struct OfflineCachePreferences {
  OfflineSyncSchedule schedule;
  uint8_t gib_limit{4};
  bool enabled{};

  constexpr uint32_t packed() const {
    return schedule.minute_of_day | (static_cast<uint32_t>(schedule.frequency) << 11) |
           (static_cast<uint32_t>(gib_limit) << 14) | (static_cast<uint32_t>(schedule.prefer_screen_off) << 19) |
           (static_cast<uint32_t>(enabled) << 20);
  }

  static constexpr OfflineCachePreferences unpack(uint32_t value) {
    return {{static_cast<OfflineSyncFrequency>((value >> 11) & 7),
             static_cast<uint16_t>(value & 2047), static_cast<bool>(value & (1u << 19))},
            static_cast<uint8_t>((value >> 14) & 31), static_cast<bool>(value & (1u << 20))};
  }

  constexpr uint64_t byte_limit() const {
    return gib_limit ? static_cast<uint64_t>(gib_limit) * 1024 * 1024 * 1024
                     : static_cast<uint64_t>(-1);
  }
};

inline std::atomic<uint32_t> active_offline_preferences{OfflineCachePreferences{}.packed()};

inline std::optional<CaptureDateRange> resolve_offline_dates(const CaptureDateSettings &settings,
                                                            std::optional<std::chrono::sys_days> today,
                                                            uint32_t last_cached_minute) {
  if (!today && settings.needs_time() && last_cached_minute) {
    using namespace std::chrono;
    today = sys_days{floor<days>(minutes{last_cached_minute})};
  }
  return settings.resolve(today);
}

}  // namespace espframe::native
