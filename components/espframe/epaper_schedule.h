#pragma once

#include <algorithm>
#include <cstdint>

namespace esphome::espframe {

class EPaperSchedule {
 public:
  static constexpr uint32_t MIN_REFRESH_MS = 180'000;
  static constexpr uint32_t DEFAULT_INTERVAL_MS = 900'000;
  static constexpr uint32_t MAINTENANCE_MS = 86'400'000;

  enum class Action { NONE, FETCH_PHOTO, REFRESH_LAST_FRAME };

  void set_interval(uint32_t milliseconds) {
    this->interval_ = std::clamp(milliseconds, MIN_REFRESH_MS, MAINTENANCE_MS);
  }
  void set_paused(bool paused) { this->paused_ = paused; }
  void request_next() { this->next_pending_ = true; }
  void source_changed() {
    this->retry_delay_ = 0;
    this->request_next();
  }

  bool panel_failed() const { return this->panel_failed_; }
  // A partial transfer can leave the panel different from the last saved frame.
  bool can_reuse_photo() const { return this->has_photo_ && !this->panel_failed_; }

  bool can_refresh(uint32_t now) const {
    return !this->has_refresh_attempt_ || now - this->last_refresh_attempt_ >= MIN_REFRESH_MS;
  }

  Action next_action(uint32_t now, bool can_fetch) const {
    if (!this->can_refresh(now)) return Action::NONE;
    const bool scheduled = !this->paused_ &&
                           (!this->has_photo_ || now - this->last_photo_ >= this->interval_);
    const bool can_retry = !this->retry_delay_ || now - this->last_fetch_failure_ >= this->retry_delay_;
    if (can_fetch && can_retry && (this->next_pending_ || scheduled))
      return Action::FETCH_PHOTO;
    // A new photo also refreshes the panel. Only redraw the previous image
    // when no photo is due or the source is unavailable.
    if (this->retry_redraw_ || (this->has_frame_ && now - this->last_refresh_success_ >= MAINTENANCE_MS))
      return Action::REFRESH_LAST_FRAME;
    return Action::NONE;
  }

  void begin_fetch() {
    this->manual_fetch_ = this->next_pending_;
    this->next_pending_ = false;
  }
  void fetch_failed(uint32_t now) {
    this->last_fetch_failure_ = now;
    this->retry_delay_ = this->retry_delay_ == 0 ? 30'000 : std::min<uint32_t>(900'000, this->retry_delay_ * 2);
    this->next_pending_ |= this->manual_fetch_;
  }
  // A library can return the current photo again. Keep the slideshow on its
  // normal cadence without spending an e-paper refresh or resetting maintenance.
  void keep_current_photo(uint32_t now) {
    this->last_photo_ = now;
    this->retry_delay_ = 0;
  }

  void start_refresh(uint32_t now) {
    this->has_refresh_attempt_ = true;
    this->last_refresh_attempt_ = now;
  }
  void refresh_failed(uint32_t now, bool new_photo) {
    this->start_refresh(now);
    this->panel_failed_ = true;
    // The setup card and maintenance frame can be redrawn without a network request.
    this->retry_redraw_ = !new_photo;
    if (new_photo) this->request_next();
  }
  void finish_refresh(uint32_t now, bool new_photo) {
    this->panel_failed_ = false;
    this->retry_redraw_ = false;
    this->has_frame_ = true;
    this->last_refresh_success_ = now;
    this->last_refresh_attempt_ = now;
    if (new_photo) {
      this->has_photo_ = true;
      this->last_photo_ = now;
      this->retry_delay_ = 0;
    }
  }

 private:
  uint32_t interval_{DEFAULT_INTERVAL_MS};
  uint32_t last_refresh_attempt_{0};
  uint32_t last_refresh_success_{0};
  uint32_t last_photo_{0};
  uint32_t last_fetch_failure_{0};
  uint32_t retry_delay_{0};
  bool has_refresh_attempt_{false};
  bool panel_failed_{false};
  bool retry_redraw_{false};
  bool has_frame_{false};
  bool has_photo_{false};
  bool paused_{false};
  bool next_pending_{false};
  bool manual_fetch_{false};
};

inline EPaperSchedule &epaper_schedule() {
  static EPaperSchedule schedule;
  return schedule;
}

}  // namespace esphome::espframe
