#include "sd_card.h"

#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "sdmmc_cmd.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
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

using Clock = std::chrono::steady_clock;
constexpr unsigned test_blocks = 16;
constexpr unsigned block_size = 4096;

uint32_t speed(Clock::time_point started) {
  const auto us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - started).count();
  return (test_blocks * block_size / 1024) * 1'000'000 / std::max<int64_t>(1, us);
}

bool test_volume(char drive, CardInfo &info) {
  // Never truncate an existing file, even after an earlier interrupted test.
  const std::unique_ptr<BYTE[]> buffer(new (std::nothrow) BYTE[block_size]);
  if (!buffer)
    return false;
  FIL file{};
  char path[] = "0:/ESPTEST0.TMP";
  path[0] = drive;
  for (char index = '0'; ; ++index) {
    path[10] = index;
    const auto opened = f_open(&file, path, FA_CREATE_NEW | FA_WRITE);
    if (opened == FR_OK)
      break;
    if (opened != FR_EXIST || index == '9')
      return false;
  }
  const auto start = Clock::now();
  bool ok = true;
  for (unsigned i = 0; ok && i < test_blocks; ++i) {
    for (unsigned j = 0; j < block_size; ++j)
      buffer[j] = static_cast<BYTE>(i + j);
    UINT written{};
    ok = f_write(&file, buffer.get(), block_size, &written) == FR_OK && written == block_size;
  }
  ok = f_close(&file) == FR_OK && ok;
  const auto write_speed = speed(start);
  const auto read_start = Clock::now();
  if (ok && f_open(&file, path, FA_READ) == FR_OK) {
    for (unsigned i = 0; ok && i < test_blocks; ++i) {
      UINT received{};
      ok = f_read(&file, buffer.get(), block_size, &received) == FR_OK && received == block_size;
      for (unsigned j = 0; ok && j < block_size; ++j)
        ok = buffer[j] == static_cast<BYTE>(i + j);
    }
    ok = f_close(&file) == FR_OK && ok;
  } else {
    ok = false;
  }
  const auto read_speed = speed(read_start);
  if (f_unlink(path) != FR_OK || !ok)
    return false;
  info.write_kib_s = write_speed;
  info.read_kib_s = read_speed;
  return true;
}

CardInfo identify(const sdmmc_card_t &card) {
  CardInfo info;
  info.state = CardState::Error;
  const auto &cid = card.cid;
  info.capacity_mib = static_cast<uint64_t>(static_cast<uint32_t>(card.csd.capacity)) * card.csd.sector_size >> 20;
  info.model.assign(cid.name, strnlen(cid.name, sizeof(cid.name)));
  for (char &c : info.model)
    if (c < ' ' || c > '~')
      c = '?';
  char key[96];
  std::snprintf(key, sizeof(key), "%d:%d:%d:%d:%d:%d:", cid.mfg_id, cid.oem_id, cid.revision, cid.serial,
                cid.date, card.csd.capacity);
  info.identity = key + info.model;
  return info;
}

void check_volume(CardInfo &info, const char *path, CardAction action) {
  FATFS *fs{};
  DWORD free{};
  if (f_getfree(path, &free, &fs) != FR_OK)
    return;
  const uint64_t cluster_bytes = static_cast<uint64_t>(fs->csize) * fs->ssize;
  info.total_mib = ((fs->n_fatent - 2) * cluster_bytes) >> 20;
  info.free_mib = (free * cluster_bytes) >> 20;
  info.filesystem = fs->fs_type == FS_FAT32 ? "FAT32" : fs->fs_type == FS_FAT16 ? "FAT16" : "FAT12";
  if (action != CardAction::Probe && !test_volume(path[0], info))
    return;
  info.state = free * cluster_bytes < block_size * test_blocks ? CardState::Full : CardState::Ready;
}

void inspect_volume(sdmmc_card_t &card, CardInfo &info, CardAction action) {
  BYTE drive{};
  if (ff_diskio_get_drive(&drive) != ESP_OK)
    return;
  VolToPart[drive] = {drive, 0};
  ff_diskio_register_sdmmc(drive, &card);
  const char path[]{static_cast<char>('0' + drive), ':', '\0'};
  FRESULT result = FR_OK;
  if (action == CardAction::Format) {
    const std::unique_ptr<BYTE[]> work(new (std::nothrow) BYTE[block_size]);
    const MKFS_PARM options{.fmt = FM_FAT | FM_FAT32, .n_fat = 2, .align = 0, .n_root = 0, .au_size = 0};
    result = work ? f_mkfs(path, &options, work.get(), block_size) : FR_NOT_ENOUGH_CORE;
  }
  if (result == FR_OK) {
    FATFS volume{};
    result = f_mount(&volume, path, 1);
    if (result == FR_OK)
      check_volume(info, path, action);
    else if (action == CardAction::Probe && result == FR_NO_FILESYSTEM)
      info.state = CardState::Unformatted;
    if (f_mount(nullptr, path, 0) != FR_OK)
      info.state = CardState::Error;
  }
  ff_diskio_unregister(drive);
  if (result != FR_OK)
    ESP_LOGW("sd-card", "Volume check failed (%d)", static_cast<int>(result));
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

CardInfo SdCard::inspect(CardAction action, const std::string &expected_identity) {
  CardInfo info;
  info.state = CardState::Error;
  if (this->card_) {
    if (action == CardAction::Format || this->status() != ESP_OK)
      return info;
    info = identify(*this->card_);
    const BYTE drive = ff_diskio_get_pdrv_card(this->card_);
    if (drive < FF_VOLUMES) {
      const char path[]{static_cast<char>('0' + drive), ':', '\0'};
      check_volume(info, path, action);
    }
    return info;
  }

  sdmmc_host_t host = SDMMC_HOST_DEFAULT();
  if (this->prepare_host_(host) != ESP_OK)
    return info;
  auto result = host.init();
  if (result == ESP_OK) {
    const auto slot = card_slot();
    result = sdmmc_host_init_slot(host.slot, &slot);
    if (result == ESP_OK) {
      sdmmc_card_t card{};
      result = sdmmc_card_init(&host, &card);
      if (result == ESP_OK) {
        info = identify(card);
        // Compare on the same powered, initialized card used by f_mkfs.
        if (action == CardAction::Format && (expected_identity.empty() || expected_identity != info.identity))
          info.state = CardState::Changed;
        else
          inspect_volume(card, info, action);
        sdmmc_card_deinit(&card);
      } else if (result == ESP_ERR_TIMEOUT || result == ESP_ERR_NOT_FOUND) {
        info.state = CardState::NoResponse;
      }
    }
    if (sdmmc_host_deinit_slot(host.slot) != ESP_OK)
      info.state = CardState::Error;
  }
  if (this->unmount() != ESP_OK)
    info.state = CardState::Error;
  if (result != ESP_OK)
    ESP_LOGW("sd-card", "Card initialization failed (%s)", esp_err_to_name(result));
  return info;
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
