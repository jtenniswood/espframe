#include "components/espframe/epaper_album_pages.h"
#include "components/espframe/epaper_schedule.h"

#include <cassert>

using esphome::espframe::EPaperSchedule;
using Action = EPaperSchedule::Action;
using Setup = EPaperSchedule::Setup;

int main() {
  esphome::espframe::EPaperAlbumPages album_pages;
  assert(album_pages.page_for("family") == 1);
  album_pages.advance("family", 1, true);
  album_pages.advance("trips", 1, true);
  album_pages.advance("trips", 2, true);
  assert(album_pages.page_for("family") == 2);
  assert(album_pages.page_for("trips") == 3);
  album_pages.advance("trips", 3, false);
  assert(album_pages.page_for("trips") == 1);
  assert(album_pages.page_for("family") == 2);
  album_pages.clear();
  assert(album_pages.page_for("family") == 1);

  {
    esphome::espframe::EPaperSchedule player;
    player.start_refresh(1000);
    player.finish_refresh(1000, true);
    player.keep_current_photo(901000);
    assert(player.next_action(1800999, true) == esphome::espframe::EPaperSchedule::Action::NONE);
    assert(player.next_action(1801000, true) == esphome::espframe::EPaperSchedule::Action::FETCH_PHOTO);
    assert(player.next_action(86401000, true) == Action::FETCH_PHOTO);
    player.begin_fetch();
    player.keep_current_photo(86401000);
    assert(player.next_action(86401001, true) == Action::REFRESH_LAST_FRAME);
  }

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
  assert(schedule.next_action(5'101, false) == Action::NONE);
  assert(schedule.next_action(5'101, true) == Action::FETCH_PHOTO);
  assert(schedule.next_action(185'099, true) == Action::FETCH_PHOTO);
  assert(schedule.next_action(185'100, true) == Action::FETCH_PHOTO);
  schedule.begin_fetch();
  assert(schedule.manual_fetch());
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

  EPaperSchedule changed;
  changed.begin_fetch();
  changed.fetch_failed(100);
  changed.request_next();
  assert(changed.next_action(200, true) == Action::FETCH_PHOTO);
  changed.source_changed();
  assert(changed.next_action(200, true) == Action::FETCH_PHOTO);
  changed.begin_fetch();
  changed.start_refresh(200);
  changed.finish_refresh(300, true);
  changed.source_changed();
  assert(changed.next_action(301, true) == Action::NONE);
  assert(changed.next_action(180300, true) == Action::FETCH_PHOTO);

  // A manual press during a transfer queues one more update. Pausing and
  // the normal five-minute interval are preserved across both updates.
  EPaperSchedule demand;
  demand.set_interval(300'000);
  demand.set_paused(true);
  demand.start_refresh(100);
  demand.request_next();
  demand.request_next();
  demand.finish_refresh(200, true);
  assert(demand.next_action(201, true) == Action::FETCH_PHOTO);
  demand.begin_fetch();
  assert(demand.manual_fetch() && !demand.photo_queued());
  demand.start_refresh(202);
  demand.finish_refresh(300, true);
  assert(demand.next_action(300'300, true) == Action::NONE);
  demand.set_paused(false);
  assert(demand.next_action(300'299, true) == Action::NONE);
  assert(demand.next_action(300'300, true) == Action::FETCH_PHOTO);
  demand.begin_fetch();
  assert(!demand.manual_fetch());
  demand.refresh_failed(300'400, true);
  demand.request_next();
  assert(demand.next_action(300'401, true) == Action::FETCH_PHOTO);
  demand.begin_fetch();
  demand.fetch_failed(300'450);
  assert(demand.next_action(480'401, false) == Action::NONE);
  assert(demand.next_action(480'401, true) == Action::FETCH_PHOTO);

  EPaperSchedule daily;
  daily.set_interval(EPaperSchedule::MAINTENANCE_MS);
  daily.finish_refresh(0, true);
  assert(daily.next_action(EPaperSchedule::MAINTENANCE_MS, true) == Action::FETCH_PHOTO);
  daily.begin_fetch();
  daily.fetch_failed(EPaperSchedule::MAINTENANCE_MS);
  assert(daily.next_action(EPaperSchedule::MAINTENANCE_MS, true) == Action::REFRESH_LAST_FRAME);

  // A configured device that starts offline can show the recovery AP.
  // Do not refresh on every poll, or overwrite a photo during an outage.
  EPaperSchedule setup;
  assert(setup.next_action(0, false) == Action::NONE);
  assert(setup.next_action(50, false, Setup::AVAILABLE) == Action::REFRESH_LAST_FRAME);
  setup.start_refresh(50);
  setup.finish_refresh(100, false);
  assert(!setup.has_photo());
  assert(setup.next_action(180099, false, Setup::CHANGED) == Action::NONE);
  assert(setup.next_action(180100, false, Setup::AVAILABLE) == Action::NONE);
  assert(setup.next_action(180100, false, Setup::CHANGED) == Action::REFRESH_LAST_FRAME);
  assert(setup.next_action(180100, true, Setup::CHANGED) == Action::FETCH_PHOTO);
  setup.finish_refresh(180200, false);
  assert(setup.next_action(360200, false, Setup::AVAILABLE) == Action::NONE);
  assert(setup.next_action(360200, false, Setup::CHANGED) == Action::REFRESH_LAST_FRAME);
  setup.finish_refresh(360300, true);
  assert(setup.has_photo());
  assert(setup.next_action(540300, false, Setup::CHANGED) == Action::NONE);

  EPaperSchedule recovery;
  assert(!recovery.can_reuse_photo());
  recovery.refresh_failed(100, false);  // Initial setup card, no Wi-Fi yet.
  assert(recovery.panel_failed());
  assert(recovery.next_action(180099, false) == Action::NONE);
  assert(recovery.next_action(180100, false) == Action::REFRESH_LAST_FRAME);
  recovery.finish_refresh(180200, false);
  assert(!recovery.panel_failed() && !recovery.can_reuse_photo());
  assert(recovery.next_action(360200, false) == Action::NONE);
  recovery.finish_refresh(360300, true);
  assert(recovery.can_reuse_photo());
  recovery.set_paused(true);
  recovery.refresh_failed(540400, true);  // A failed manual change can leave a partial frame.
  assert(!recovery.can_reuse_photo());
  assert(recovery.next_action(720399, true) == Action::NONE);
  assert(recovery.next_action(720400, true) == Action::RETRY_PHOTO);
  assert(recovery.next_action(720400, false) == Action::RETRY_PHOTO);
  recovery.finish_refresh(720500, true);
  assert(recovery.can_reuse_photo());
  recovery.refresh_failed(720500 + EPaperSchedule::MAINTENANCE_MS, false);
  assert(!recovery.can_reuse_photo());
  assert(recovery.next_action(900500 + EPaperSchedule::MAINTENANCE_MS, false) == Action::REFRESH_LAST_FRAME);
  recovery.finish_refresh(900600 + EPaperSchedule::MAINTENANCE_MS, false);
  assert(recovery.can_reuse_photo());

  // A filter change must discard interrupted renders and stale retries.
  for (bool interrupted : {false, true}) {
    EPaperSchedule change;
    change.start_refresh(100);
    change.finish_refresh(200, true);
    if (!interrupted) change.refresh_failed(180200, true);
    change.source_changed(interrupted);
    assert(!change.can_reuse_photo());
    assert(change.next_action(360200, true) == Action::FETCH_PHOTO);
    assert(change.next_action(EPaperSchedule::MAINTENANCE_MS + 1000, false) == Action::NONE);
  }

  EPaperSchedule superseded;
  superseded.start_refresh(500);
  superseded.source_changed();
  superseded.refresh_failed(600, true);
  assert(superseded.photo_queued() && !superseded.can_reuse_photo());
  assert(superseded.next_action(180600, false) == Action::NONE);
  assert(superseded.next_action(180600, true) == Action::FETCH_PHOTO);
  superseded.begin_fetch();
  assert(!superseded.photo_queued());

  EPaperSchedule wrapping;
  wrapping.start_refresh(UINT32_MAX - 10);
  wrapping.finish_refresh(UINT32_MAX - 5, true);
  wrapping.set_interval(1);
  assert(wrapping.next_action(179'993, true) == Action::NONE);
  assert(wrapping.next_action(179'994, true) == Action::FETCH_PHOTO);
}
