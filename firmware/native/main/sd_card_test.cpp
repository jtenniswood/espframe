#include "sd_card_test.h"

#include "native_network.h"
#include "sd_card.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <array>
#include <cerrno>
#include <cinttypes>
#include <fcntl.h>
#include <unistd.h>

namespace espframe::native {
namespace {

constexpr char tag[] = "sd-card-test";
constexpr char test_file[] = "/sdcard/EFTEST.TMP";
constexpr unsigned blocks = 1024;

void report_memory(const char *stage) {
  constexpr auto internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  constexpr auto psram = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  ESP_LOGI(tag, "%s: internal free=%zu largest=%zu; PSRAM free=%zu largest=%zu", stage,
           heap_caps_get_free_size(internal), heap_caps_get_largest_free_block(internal),
           heap_caps_get_free_size(psram), heap_caps_get_largest_free_block(psram));
}

uint8_t test_byte(unsigned block, unsigned offset) {
  return static_cast<uint8_t>((block * 61) ^ (block >> 8) ^ offset ^ (offset >> 8));
}

bool verify_io() {
  const auto file = open(test_file, O_CREAT | O_EXCL | O_RDWR, 0600);
  if (file < 0) {
    ESP_LOGW(tag, "Could not create %s (errno=%d)", test_file, errno);
    return false;
  }
  alignas(64) std::array<uint8_t, 4096> buffer{};
  bool ok = true;
  const auto write_start = esp_timer_get_time();
  for (unsigned block = 0; ok && block < blocks; ++block) {
    for (unsigned i = 0; i < buffer.size(); ++i)
      buffer[i] = test_byte(block, i);
    ok = write(file, buffer.data(), buffer.size()) == static_cast<ssize_t>(buffer.size());
    vTaskDelay(1);
  }
  ok = ok && fsync(file) == 0 && lseek(file, 0, SEEK_SET) == 0;
  const auto read_start = esp_timer_get_time();
  for (unsigned block = 0; ok && block < blocks; ++block) {
    ok = read(file, buffer.data(), buffer.size()) == static_cast<ssize_t>(buffer.size());
    for (unsigned i = 0; ok && i < buffer.size(); ++i)
      ok = buffer[i] == test_byte(block, i);
    vTaskDelay(1);
  }

  const auto read_done = esp_timer_get_time();
  const bool closed = close(file) == 0;
  const bool removed = unlink(test_file) == 0;
  if (!(ok && closed && removed)) {
    ESP_LOGW(tag, "SD card I/O verification failed (data=%d close=%d cleanup=%d)", ok, closed, removed);
    return false;
  }
  ESP_LOGI(tag, "Verified %zu bytes (write and sync %" PRId64 " ms, read %" PRId64 " ms)",
           blocks * buffer.size(), (read_start - write_start) / 1000, (read_done - read_start) / 1000);
  return true;
}

void test(NativeNetwork &network) {
  const auto deadline = esp_timer_get_time() + 30'000'000;
  // Give Wi-Fi time to associate so the normal slideshow can run during I/O.
  while (!network.photo_connection() && esp_timer_get_time() < deadline)
    vTaskDelay(pdMS_TO_TICKS(250));

  const auto before = network.photo_connection();
  report_memory("before mount");
  SdCard card;
  if (const auto result = card.mount(); result != ESP_OK) {
    ESP_LOGW(tag, "Card mount failed (%s)", esp_err_to_name(result));
  } else {
    report_memory("mounted");
    const bool verified = verify_io();
    const auto unmounted = card.unmount();
    ESP_LOGI(tag, "SD card test complete (I/O=%s, unmount=%s)", verified ? "passed" : "failed",
             esp_err_to_name(unmounted));
  }
  ESP_LOGI(tag, "Photo connection generation before=%" PRIu32 " after=%" PRIu32, before, network.photo_connection());
  report_memory("after unmount");
}

}  // namespace

void start_sd_card_test(NativeNetwork &network) {
  if (xTaskCreate([](void *context) {
        test(*static_cast<NativeNetwork *>(context));
        vTaskDelete(nullptr);
      }, "sd-card-test", 10240, &network, 1, nullptr) != pdPASS)
    ESP_LOGW(tag, "Could not start SD card test");
}

}  // namespace espframe::native
