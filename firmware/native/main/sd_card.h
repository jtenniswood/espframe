#pragma once

#include "driver/sdmmc_types.h"
#include "esp_err.h"
#include "sd_pwr_ctrl.h"

namespace espframe::native {

// The owning worker must close all files before unmounting the volume.
class SdCard {
 public:
  static constexpr char mount_path[] = "/sdcard";

  SdCard() = default;
  ~SdCard();
  SdCard(const SdCard &) = delete;
  SdCard &operator=(const SdCard &) = delete;

  esp_err_t mount();
  esp_err_t unmount();
  esp_err_t format();
  esp_err_t status() const;

 private:
  esp_err_t prepare_host_(sdmmc_host_t &host);

  sd_pwr_ctrl_handle_t power_{};
  sdmmc_card_t *card_{};
};

}  // namespace espframe::native
