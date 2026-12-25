#include "offline_sync_schedule.h"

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
}
