#pragma once

#include "../components/espframe/automation_controller.h"
#include "../components/espframe/firmware_version.h"
#include <cstdio>
#include <cstdlib>

// Only the hardware endpoints are replaced. Rotation actions and select callbacks
// come from production YAML; scripts, switches and delays use ESPHome's runtime.
struct AutomationTestDisplay {
  int rotation = -1;
  void set_rotation(int value) { rotation = value; }
};
struct AutomationTestCore {
  template<typename Display, typename Pairing>
  void apply_screen_rotation(const std::string &option, const std::array<int, 4> &rotations,
                             Display *display, Pairing *pairing) {
    esphome::espframe::apply_rotation_plan(esphome::espframe::rotation_plan(option, rotations), display, pairing);
  }
};
struct AutomationTestState {
  int target_slot = 0, active_slot = 0;
  struct { bool workflow_busy = false; } portrait;
  struct { bool fetch_in_flight[3]{}; } slot_flags;
};
// The HTTP OTA platform is unavailable on the host. Model the two ways
// ESPHome publishes AVAILABLE for the same release.
struct AutomationTestUpdate {
  struct {
    const char *current_version = "v2.1.0";
    const char *latest_version = "v2.1.1";
  } update_info;
  int installs = 0;
  bool error = false;
  void (*callback)() = nullptr;

  void add_on_state_callback(void (*fn)()) { callback = fn; }
  bool status_has_error() const { return error; }
  void publish_available(bool failed) {
    error = failed;
    callback();
  }
};
inline void automation_require(bool passed, const char *message) {
  if (passed) return;
  std::fprintf(stderr, "Automation runtime FAIL: %s\n", message);
  std::exit(1);
}
