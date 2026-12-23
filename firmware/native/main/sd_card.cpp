#include "sd_card.h"

#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "sdmmc_cmd.h"

#include <memory>
#include <new>

namespace espframe::native {
namespace {

sdmmc_slot_config_t card_slot() {
  sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
  slot.width = 4;
  slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
  return slot;
}

esp_err_t format_card(sdmmc_card_t &card) {
  constexpr size_t work_size = 4096;
  const std::unique_ptr<uint8_t[]> work(new (std::nothrow) uint8_t[work_size]);
  if (!work)
    return ESP_ERR_NO_MEM;

  BYTE drive{};
  if (const auto result = ff_diskio_get_drive(&drive); result != ESP_OK)
    return result;
  // Use a free drive and a new partition spanning the card.
  VolToPart[drive] = {drive, 0};
  ff_diskio_register_sdmmc(drive, &card);
  const char path[]{static_cast<char>('0' + drive), ':', '\0'};
  const MKFS_PARM options{.fmt = FM_FAT | FM_FAT32, .n_fat = 2, .align = 0, .n_root = 0, .au_size = 0};
  const auto result = f_mkfs(path, &options, work.get(), work_size);
  ff_diskio_unregister(drive);
  if (result == FR_OK)
    return ESP_OK;
  ESP_LOGW("sd-card", "Format failed (%d)", static_cast<int>(result));
  return ESP_FAIL;
}

}  // namespace

SdCard::~SdCard() { this->unmount(); }

esp_err_t SdCard::prepare_host_(sdmmc_host_t &host) {
  // The onboard card uses the fixed P4 pins on slot 0. ESP-Hosted keeps
  // slot 1 for the C6, including when mount fails or the card is removed.
  host.slot = SDMMC_HOST_SLOT_0;
  host.flags &= ~SDMMC_HOST_FLAG_DDR;
  host.unaligned_multi_block_rw_max_chunk_size = 8;

  if (!this->power_) {
    const sd_pwr_ctrl_ldo_config_t power_config{.ldo_chan_id = 4};
    if (const auto result = sd_pwr_ctrl_new_on_chip_ldo(&power_config, &this->power_); result != ESP_OK)
      return result;
  }
  host.pwr_ctrl_handle = this->power_;
  return ESP_OK;
}

esp_err_t SdCard::mount() {
  if (this->card_)
    return ESP_OK;
  sdmmc_host_t host = SDMMC_HOST_DEFAULT();
  if (const auto result = this->prepare_host_(host); result != ESP_OK)
    return result;
  const auto slot = card_slot();

  esp_vfs_fat_sdmmc_mount_config_t config{};
  config.max_files = 5;
  const auto result = esp_vfs_fat_sdmmc_mount(mount_path, &host, &slot, &config, &this->card_);
  if (result != ESP_OK)
    this->unmount();
  return result;
}

esp_err_t SdCard::format() {
  if (this->card_)
    return ESP_ERR_INVALID_STATE;

  sdmmc_host_t host = SDMMC_HOST_DEFAULT();
  if (const auto result = this->prepare_host_(host); result != ESP_OK)
    return result;
  auto result = host.init();
  if (result == ESP_OK) {
    const auto slot = card_slot();
    result = sdmmc_host_init_slot(host.slot, &slot);
    if (result == ESP_OK) {
      sdmmc_card_t card{};
      result = sdmmc_card_init(&host, &card);
      if (result == ESP_OK) {
        result = format_card(card);
        sdmmc_card_deinit(&card);
      }
    }
    const auto released = sdmmc_host_deinit_slot(host.slot);
    if (result == ESP_OK)
      result = released;
  }
  const auto powered_down = this->unmount();
  if (result != ESP_OK)
    return result;
  if (powered_down != ESP_OK)
    return powered_down;

  result = this->mount();
  return result == ESP_OK ? this->unmount() : result;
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
