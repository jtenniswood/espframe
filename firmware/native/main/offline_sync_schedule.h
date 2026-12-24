#pragma once

#include <chrono>
#include <cstdint>
#include <optional>

namespace espframe::native {

enum class OfflineSyncFrequency : uint8_t { Manual, Hourly, Daily, Weekly, Monthly };

struct OfflineSyncSchedule {
  OfflineSyncFrequency frequency{OfflineSyncFrequency::Daily};
  uint16_t minute_of_day{120};
  bool prefer_screen_off{true};
};

// Convert local civil time to a slot ID. A repeated hour during a clock change
// has the same ID. A skipped slot can run at the first available opportunity.
using OfflineSyncSlot = std::chrono::local_time<std::chrono::minutes>;

inline std::optional<OfflineSyncSlot> offline_sync_slot(OfflineSyncSlot local, OfflineSyncSchedule schedule) {
  using namespace std::chrono;
  const auto today = floor<days>(local);
  const auto time = minutes{schedule.minute_of_day % 1440};
  switch (schedule.frequency) {
    case OfflineSyncFrequency::Manual:
      return {};
    case OfflineSyncFrequency::Hourly: {
      const auto start = floor<hours>(local) + time % hours{1};
      return start > local ? start - hours{1} : start;
    }
    case OfflineSyncFrequency::Daily: {
      const auto start = today + time;
      return start > local ? start - days{1} : start;
    }
    case OfflineSyncFrequency::Weekly: {
      const auto monday = today - days{(weekday{today}.iso_encoding() + 6) % 7};
      const auto start = monday + time;
      return start > local ? start - days{7} : start;
    }
    case OfflineSyncFrequency::Monthly: {
      const auto current = year_month_day{today}.year() / year_month_day{today}.month();
      const auto start = local_days{current / 1} + time;
      return start > local ? local_days{(current - months{1}) / 1} + time : start;
    }
  }
  return {};
}

class OfflineSyncScheduler {
 public:
  using Slot = OfflineSyncSlot;
  using Moment = std::chrono::steady_clock::time_point;
  enum class State { Idle, WaitingForConnection, WaitingForScreen, RetryDelay, Ready, Running };

  void restore_completed_slot(std::optional<Slot> slot) { this->settled_ = slot; }
  std::optional<Slot> completed_slot() const { return this->settled_; }

  bool waiting_for_screen() const { return this->screen_only_; }

  void request_manual(bool screen_only = false) {
    if (!this->running_) {
      this->screen_only_ = screen_only;
      this->manual_ = true;
      this->retry_manual_ = false;
    }
  }

  State state(OfflineSyncSchedule schedule, std::optional<Slot> local, Moment now,
              bool reachable, bool screen_off) const {
    if (this->running_)
      return State::Running;
    const auto due = local ? offline_sync_slot(*local, schedule) : std::nullopt;
    if (!this->manual_ && (!due || (this->settled_ && *due <= *this->settled_)))
      return State::Idle;
    if (!reachable)
      return State::WaitingForConnection;
    if ((!this->manual_ || this->retry_manual_) && now < this->retry_after_)
      return State::RetryDelay;
    if (this->screen_only_ && !screen_off)
      return State::WaitingForScreen;
    const auto screen_wait = schedule.frequency == OfflineSyncFrequency::Hourly
                                 ? std::chrono::minutes{30} : std::chrono::minutes{120};
    if (!this->manual_ && schedule.prefer_screen_off && !screen_off && *local - *due < screen_wait)
      return State::WaitingForScreen;
    return State::Ready;
  }

  bool start(OfflineSyncSchedule schedule, std::optional<Slot> local, Moment now, bool reachable, bool screen_off) {
    if (this->state(schedule, local, now, reachable, screen_off) != State::Ready)
      return false;
    this->running_ = true;
    this->started_manually_ = this->manual_;
    this->manual_ = false;
    this->retry_manual_ = false;
    this->running_slot_ = local ? offline_sync_slot(*local, schedule) : std::nullopt;
    return true;
  }

  enum class Result { Completed, Cancelled, Retry };
  void finish(Result result, Moment now) {
    if (!this->running_)
      return;
    this->running_ = false;
    if (result == Result::Retry) {
      // Keep a failed manual request queued through a temporary outage.
      this->retry_after_ = now + std::chrono::minutes{5};
      this->manual_ = this->started_manually_;
      this->retry_manual_ = this->manual_;
    } else {
      if (this->running_slot_ && (!this->settled_ || *this->running_slot_ > *this->settled_))
        this->settled_ = this->running_slot_;
      this->screen_only_ = false;
      this->retry_after_ = Moment{};
      this->retry_manual_ = false;
    }
    this->running_slot_.reset();
  }

  void cancel(Moment now) {
    this->screen_only_ = false;
    this->manual_ = false;
    this->retry_manual_ = false;
    this->finish(Result::Cancelled, now);
  }

 private:
  std::optional<Slot> settled_;
  std::optional<Slot> running_slot_;
  Moment retry_after_{};
  bool manual_{};
  bool screen_only_{};
  bool started_manually_{};
  bool retry_manual_{};
  bool running_{};
};

}  // namespace espframe::native
