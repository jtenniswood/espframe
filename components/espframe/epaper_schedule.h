#pragma once

#include <algorithm>
#include <cstdint>

namespace esphome::espframe {

class EPaperSchedule {
 public:
  static constexpr uint32_t MIN_REFRESH_MS = 180'000;
  static constexpr uint32_t DEFAULT_INTERVAL_MS = 900'000;
  static constexpr uint32_t MAINTENANCE_MS = 86'400'000;

  enum class Setup { NONE, AVAILABLE, CHANGED };
  enum class Action { NONE, FETCH_PHOTO, RETRY_PHOTO, REFRESH_LAST_FRAME };

  void set_interval(uint32_t milliseconds) {
    this->interval_ = std::clamp(milliseconds, MIN_REFRESH_MS, MAINTENANCE_MS);
  }
  void set_paused(bool paused) { this->paused_ = paused; }
  // A physical or remote Next press can bypass both the automatic interval
  // and a failed download's backoff. Coalesce presses while a transfer runs.
  void request_next() {
    this->next_pending_ = this->on_demand_ = true;
    this->retry_delay_ = 0;
  }
  bool manual_fetch() const { return this->manual_fetch_; }
  void source_changed(bool interrupted_render = false) {
    // The driver buffer doubles as the retained frame. Never replay an
    // incomplete image or a pending retry from a previous photo source.
    if (interrupted_render || this->retry_ == Action::RETRY_PHOTO) {
      this->retry_ = Action::NONE;
      this->has_frame_ = this->has_photo_ = false;
    }
    this->retry_delay_ = 0;
    this->next_pending_ = true;
  }

  bool has_photo() const { return this->has_photo_; }
  bool panel_failed() const { return this->retry_ != Action::NONE; }
  bool photo_queued() const { return this->next_pending_; }
  // A partial transfer can leave the panel different from the last saved frame.
  bool can_reuse_photo() const { return this->has_photo_ && !this->panel_failed(); }

  bool can_refresh(uint32_t now) const {
    return !this->has_refresh_attempt_ || now - this->last_refresh_attempt_ >= MIN_REFRESH_MS;
  }

  Action next_action(uint32_t now, bool can_fetch, Setup setup = Setup::NONE) const {
    if (can_fetch && this->on_demand_) return Action::FETCH_PHOTO;
    if (!this->can_refresh(now)) return Action::NONE;
    if (this->retry_ == Action::RETRY_PHOTO) return Action::RETRY_PHOTO;
    const bool scheduled = !this->paused_ &&
                           (!this->has_photo_ || now - this->last_photo_ >= this->interval_);
    const bool can_retry = !this->retry_delay_ || now - this->last_fetch_failure_ >= this->retry_delay_;
    if (can_fetch && can_retry && (this->next_pending_ || scheduled))
      return Action::FETCH_PHOTO;
    // A new photo also refreshes the panel. Only redraw the previous image
    // when no photo is due or the source is unavailable.
    if (this->retry_ == Action::REFRESH_LAST_FRAME ||
        (!this->has_photo_ && (setup == Setup::CHANGED || (!this->has_frame_ && setup == Setup::AVAILABLE))) ||
        (this->has_frame_ && now - this->last_refresh_success_ >= MAINTENANCE_MS))
      return Action::REFRESH_LAST_FRAME;
    return Action::NONE;
  }

  void begin_fetch() {
    if (this->on_demand_ && this->retry_ == Action::RETRY_PHOTO) {
      // A manual replacement supersedes the failed photo and its asset ID.
      this->retry_ = Action::NONE;
      this->has_frame_ = this->has_photo_ = false;
    }
    this->manual_fetch_ = this->on_demand_;
    this->requested_fetch_ = this->next_pending_;
    this->next_pending_ = this->on_demand_ = false;
  }
  void fetch_failed(uint32_t now) {
    this->last_fetch_failure_ = now;
    this->retry_delay_ = this->retry_delay_ == 0 ? 30'000 : std::min<uint32_t>(900'000, this->retry_delay_ * 2);
    this->next_pending_ |= this->requested_fetch_;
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
    // A source change or Next command may have arrived during the transfer.
    if (new_photo && this->next_pending_) {
      this->has_frame_ = this->has_photo_ = false;
      this->retry_ = Action::NONE;
      return;
    }
    // A transfer failure leaves a complete image in the driver. Resend those
    // pixels even if the server is unavailable or the slideshow is paused.
    this->retry_ = new_photo ? Action::RETRY_PHOTO : Action::REFRESH_LAST_FRAME;
  }
  void finish_refresh(uint32_t now, bool new_photo) {
    this->retry_ = Action::NONE;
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
  Action retry_{Action::NONE};
  bool has_frame_{false};
  bool has_photo_{false};
  bool paused_{false};
  bool next_pending_{false};
  bool on_demand_{false};
  bool requested_fetch_{false};
  bool manual_fetch_{false};
};

inline EPaperSchedule &epaper_schedule() {
  static EPaperSchedule schedule;
  return schedule;
}

}  // namespace esphome::espframe
