#include "sd_card.h"

#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "sdmmc_cmd.h"

namespace espframe::native {

SdCard::~SdCard() { this->unmount(); }

esp_err_t SdCard::mount() {
  if (this->card_)
    return ESP_OK;

  // The onboard card uses the fixed P4 pins on slot 0. ESP-Hosted keeps
  // slot 1 for the C6, including when mount fails or the card is removed.
  sdmmc_host_t host = SDMMC_HOST_DEFAULT();
  host.slot = SDMMC_HOST_SLOT_0;
  host.flags &= ~SDMMC_HOST_FLAG_DDR;
  host.unaligned_multi_block_rw_max_chunk_size = 8;

  if (!this->power_) {
    const sd_pwr_ctrl_ldo_config_t power_config{.ldo_chan_id = 4};
    if (const auto result = sd_pwr_ctrl_new_on_chip_ldo(&power_config, &this->power_); result != ESP_OK)
      return result;
  }
  host.pwr_ctrl_handle = this->power_;

  sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
  slot.width = 4;
  slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

  esp_vfs_fat_sdmmc_mount_config_t config{};
  config.max_files = 5;
  const auto result = esp_vfs_fat_sdmmc_mount(mount_path, &host, &slot, &config, &this->card_);
  if (result != ESP_OK)
    this->unmount();
  return result;
}

esp_err_t SdCard::status() const {
  return this->card_ ? sdmmc_get_status(this->card_) : ESP_ERR_INVALID_STATE;
}

esp_err_t SdCard::unmount() {
  auto unmount_result = ESP_OK;
  if (this->card_) {
    unmount_result = esp_vfs_fat_sdcard_unmount(mount_path, this->card_);
    // ESP-IDF frees the card even when unmount reports a filesystem error.
    this->card_ = nullptr;
    if (unmount_result != ESP_OK)
      ESP_LOGW("sd-card", "Unmount failed (%s)", esp_err_to_name(unmount_result));
  }
  if (this->power_) {
    const auto result = sd_pwr_ctrl_del_on_chip_ldo(this->power_);
    if (result != ESP_OK)
      return result;
    this->power_ = nullptr;
  }
  return unmount_result;
}

}  // namespace espframe::native
