#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>

namespace espframe::native {

enum class CardAction { None, Probe, Test, Format };
enum class CardState { Unknown, NoResponse, Unformatted, Ready, Full, Changed, Error };

struct CardInfo {
  CardState state{};
  std::string identity;
  std::string model;
  const char *filesystem{""};
  uint32_t capacity_mib{};
  uint32_t total_mib{};
  uint32_t free_mib{};
  uint32_t write_kib_s{};
  uint32_t read_kib_s{};
  bool readable() const { return state == CardState::Ready || state == CardState::Full; }
};

struct CardReport {
  CardInfo info;
  CardAction action{};
  std::string token;
  bool busy{};
};

// Only the slide worker touches the card. The web task exchanges small
// snapshots with it and never holds the lock during I/O.
class CardControl {
 public:
  CardReport report() const {
    const std::lock_guard lock(this->mutex_);
    return this->report_;
  }

  bool request(CardAction action, std::string_view confirmation = {}) {
    const std::lock_guard lock(this->mutex_);
    if (this->report_.busy || action == CardAction::None)
      return false;
    if (action == CardAction::Format && (confirmation.empty() || confirmation != this->report_.token))
      return false;
    this->report_.busy = true;
    this->report_.token.clear();
    this->report_.action = action;
    this->pending_ = action;
    return true;
  }

  CardAction pending() const { return this->pending_.load(); }

  void finish(CardInfo info, uint32_t nonce) {
    const std::lock_guard lock(this->mutex_);
    this->report_.token.clear();
    if (!info.identity.empty() && (info.readable() || info.state == CardState::Unformatted))
      this->report_.token = std::to_string(nonce);
    this->report_.info = std::move(info);
    this->report_.busy = false;
    this->pending_ = CardAction::None;
  }

  void invalidate() {
    const std::lock_guard lock(this->mutex_);
    if (!this->report_.busy)
      this->report_ = {};
  }

 private:
  mutable std::mutex mutex_;
  CardReport report_;
  std::atomic<CardAction> pending_{CardAction::None};
};

inline CardControl offline_card;

}  // namespace espframe::native
