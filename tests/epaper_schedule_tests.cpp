#include "components/espframe/epaper_schedule.h"

#include <cassert>

using esphome::espframe::EPaperSchedule;
using Action = EPaperSchedule::Action;

int main() {
  EPaperSchedule schedule;
  assert(schedule.next_action(0, false) == Action::NONE);
  assert(schedule.next_action(0, true) == Action::FETCH_PHOTO);
  schedule.begin_fetch();
  schedule.start_refresh(100);
  schedule.finish_refresh(5'100, true);
  assert(schedule.next_action(905'099, true) == Action::NONE);
  assert(schedule.next_action(905'100, true) == Action::FETCH_PHOTO);

  schedule.set_paused(true);
  schedule.set_interval(1'000);
  schedule.request_next();
  schedule.request_next();
  assert(schedule.next_action(185'099, true) == Action::NONE);
  assert(schedule.next_action(185'100, true) == Action::FETCH_PHOTO);
  schedule.begin_fetch();
  assert(schedule.next_action(185'100, true) == Action::NONE);
  schedule.fetch_failed(185'100);
  assert(schedule.next_action(215'099, true) == Action::NONE);
  assert(schedule.next_action(215'100, true) == Action::FETCH_PHOTO);
  schedule.begin_fetch();
  assert(schedule.next_action(86'405'099, false) == Action::NONE);
  assert(schedule.next_action(86'405'100, false) == Action::REFRESH_LAST_FRAME);

  EPaperSchedule automatic_retry;
  automatic_retry.begin_fetch();
  automatic_retry.fetch_failed(500);
  assert(automatic_retry.next_action(30'499, true) == Action::NONE);
  automatic_retry.set_paused(true);
  assert(automatic_retry.next_action(30'500, true) == Action::NONE);
  automatic_retry.set_paused(false);
  assert(automatic_retry.next_action(30'500, true) == Action::FETCH_PHOTO);

  EPaperSchedule wrapping;
  wrapping.start_refresh(UINT32_MAX - 10);
  wrapping.finish_refresh(UINT32_MAX - 5, true);
  wrapping.set_interval(1);
  assert(wrapping.next_action(179'993, true) == Action::NONE);
  assert(wrapping.next_action(179'994, true) == Action::FETCH_PHOTO);
}
