#include "offline_cache_preferences.h"
#include "offline_card_control.h"

#include <cassert>

using namespace espframe::native;
using namespace std::chrono;

int main() {
  const auto midnight = local_days{year{2026}/12/23};
  const auto now = OfflineSyncScheduler::Moment{} + minutes{5};
  const OfflineSyncSchedule daily{OfflineSyncFrequency::Daily, 120, true};
  OfflineSyncScheduler scheduler;
  using State = OfflineSyncScheduler::State;
  using Result = OfflineSyncScheduler::Result;

  assert(scheduler.state(daily, {}, now, true, true) == State::Idle);
  scheduler.restore_completed_slot(midnight - days{1} + hours{2});
  assert(scheduler.state(daily, midnight + hours{1}, now, true, true) == State::Idle);
  assert(scheduler.state(daily, midnight + hours{2}, now, false, true) == State::WaitingForConnection);
  assert(scheduler.state(daily, midnight + hours{3}, now, true, false) == State::WaitingForScreen);
  assert(scheduler.state(daily, midnight + hours{4}, now, true, false) == State::Ready);
  assert(scheduler.start(daily, midnight + hours{3}, now, true, true));
  assert(!scheduler.start(daily, midnight + hours{3}, now, true, true));
  scheduler.finish(Result::Retry, now);
  assert(scheduler.state(daily, midnight + hours{3}, now, true, true) == State::RetryDelay);
  assert(scheduler.start(daily, midnight + hours{3}, now + minutes{5}, true, true));
  scheduler.finish(Result::Completed, now);
  assert(scheduler.completed_slot() == midnight + hours{2});
  assert(scheduler.state(daily, midnight + hours{2}, now, true, true) == State::Idle);

  const OfflineSyncSchedule hourly{OfflineSyncFrequency::Hourly, 20, true};
  const auto hourly_slot = midnight + hours{3} + minutes{20};
  assert(offline_sync_slot(hourly_slot + minutes{5}, hourly) == hourly_slot);
  assert(scheduler.state(hourly, hourly_slot + minutes{25}, now, true, false) == State::WaitingForScreen);
  assert(scheduler.state(hourly, hourly_slot + minutes{31}, now, true, false) == State::Ready);
  assert(offline_sync_slot(midnight + hours{2}, {OfflineSyncFrequency::Weekly, 120}) ==
         local_days{year{2026}/12/21} + hours{2});
  assert(offline_sync_slot(local_days{year{2027}/1/1}, {OfflineSyncFrequency::Monthly, 120}) ==
         local_days{year{2026}/12/1} + hours{2});

  const OfflineSyncSchedule manual{OfflineSyncFrequency::Manual};
  scheduler.request_manual();
  assert(scheduler.state(manual, {}, now, false, false) == State::WaitingForConnection);
  assert(scheduler.start(manual, {}, now, true, false));
  scheduler.finish(Result::Retry, now);
  assert(scheduler.state(manual, {}, now, true, false) == State::RetryDelay);
  scheduler.request_manual();
  assert(scheduler.start(manual, {}, now, true, false));
  scheduler.finish(Result::Cancelled, now);
  assert(scheduler.state(manual, {}, now, true, false) == State::Idle);

  scheduler.request_manual(true);
  assert(scheduler.state(manual, {}, now, true, false) == State::WaitingForScreen);
  assert(scheduler.start(manual, {}, now, true, true));
  assert(scheduler.waiting_for_screen());
  scheduler.finish(Result::Retry, now);
  assert(scheduler.state(manual, {}, now + hours{1}, true, false) == State::WaitingForScreen);
  scheduler.cancel(now);
  assert(!scheduler.waiting_for_screen());
  scheduler.request_manual();
  assert(scheduler.start(manual, {}, now, true, false));

  CardControl card;
  assert(!card.request(CardAction::Format));
  assert(card.request(CardAction::Probe));
  CardInfo info;
  info.identity = "test-card";
  info.state = CardState::Unformatted;
  card.finish(info, 123);
  assert(!card.request(CardAction::Format, "stale"));
  assert(card.request(CardAction::Format, "123"));
  assert(!card.request(CardAction::Probe));
  assert(card.report().token.empty());
  assert(card.report().info.identity == info.identity);
  info.state = CardState::Changed;
  card.finish(info, 456);
  assert(!card.request(CardAction::Format, "123"));
  assert(!card.request(CardAction::Format, "456"));

  CaptureDateSettings relative{.enabled = true, .relative = true, .from = {}, .through = {}, .years = false};
  const auto cached_day = sys_days{year{2024}/3/31};
  const auto cached_minute = duration_cast<minutes>(cached_day.time_since_epoch()).count() + 1439;
  const auto expected_first = sys_days{year{2024}/2/29};
  assert(resolve_offline_dates(relative, {}, cached_minute) == (CaptureDateRange{expected_first, cached_day}));
  assert(resolve_offline_dates(relative, cached_day + days{1}, cached_minute) ==
         (CaptureDateRange{sys_days{year{2024}/3/1}, sys_days{year{2024}/4/1}}));
  assert(!resolve_offline_dates(relative, {}, 0));
  const CaptureDateSettings fixed{.enabled = true, .from = "2024-02-29", .through = "2024-03-31"};
  assert(resolve_offline_dates(fixed, {}, 0) == (CaptureDateRange{expected_first, cached_day}));
}
