/*
 * MicroSD (TF) card backend for appearance streaming.
 *
 * Hardware facts for this board family (Waveshare ESP32-P4-WIFI6):
 *  - the TF socket is wired to the SDMMC slot-0 fixed IO_MUX pins
 *    (D0=39, D1=40, D2=41, D3=42, CLK=43, CMD=44);
 *  - the C6 radio owns slot 1, so the card MUST use slot 0;
 *  - slot 0 needs the on-chip LDO (channel 4) for its IO rail;
 *  - card VDD is gated by a P-MOSFET whose gate is GPIO45 (low = powered).
 *
 * The card is optional: when absent every accessor reports "not mounted" and
 * the firmware keeps using the two flash appearance partitions unchanged.
 */
#include "pet_p4_sd.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "ff.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "sdmmc_cmd.h"

#define TAG "pet-p4-sd"
#define SD_ALLOCATION_UNIT (16U * 1024U)
#define SD_MAX_FILES 4
#define SD_LDO_CHANNEL 4

static SemaphoreHandle_t s_lock;
static bool s_attempted;
static bool s_mounted;
static sdmmc_card_t *s_card;
static sd_pwr_ctrl_handle_t s_pwr;
static uint64_t s_capacity;
static uint64_t s_free;
static uint32_t s_read_kbps;
static uint32_t s_write_kbps;
static uint32_t s_raw_read_kbps;
static char s_error[32];

static bool lock_acquire(void) {
  if (!s_lock) {
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return false;
  }
  return xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE;
}

static void lock_release(void) {
  if (s_lock) xSemaphoreGive(s_lock);
}

/* Gate of the P-MOSFET feeding SD1_VDD: low turns the card on. Also used to
 * power-cycle a wedged card without resetting the whole board. */
static void card_power(bool on) {
  gpio_config_t cfg = {
    .pin_bit_mask = 1ULL << PET_P4_SD_PIN_VDD_EN,
    .mode = GPIO_MODE_OUTPUT,
    .pull_up_en = GPIO_PULLUP_DISABLE,
    .pull_down_en = GPIO_PULLDOWN_DISABLE,
    .intr_type = GPIO_INTR_DISABLE,
  };
  if (gpio_config(&cfg) != ESP_OK) {
    ESP_LOGW(TAG, "VDD_EN GPIO%d configuration failed", PET_P4_SD_PIN_VDD_EN);
    return;
  }
  gpio_set_level(PET_P4_SD_PIN_VDD_EN, on ? 0 : 1);
  if (on) vTaskDelay(pdMS_TO_TICKS(20));
}

/* One 4 MiB write+read pass so /status answers "is this card fast enough for
 * frame streaming?"; the probe file is removed afterwards. */
static void probe_speed(void) {
  const char *dir = "/sdcard/hachimo";
  const char *path = "/sdcard/hachimo/SPEED.BIN";  /* 8.3: LFN is disabled */
  mkdir(dir, 0777);
  static uint8_t chunk[8U * 1024U];
  memset(chunk, 0xa5, sizeof(chunk));
  const uint32_t total = 4U * 1024U * 1024U;

  FILE *file = fopen(path, "wb");
  if (file) {
    const int64_t started = esp_timer_get_time();
    uint32_t done = 0;
    while (done < total) {
      size_t want = total - done;
      if (want > sizeof(chunk)) want = sizeof(chunk);
      if (fwrite(chunk, 1, want, file) != want) break;
      done += (uint32_t) want;
    }
    const int64_t elapsed = esp_timer_get_time() - started;
    fclose(file);
    if (done == total && elapsed > 0) {
      s_write_kbps = (uint32_t) (((uint64_t) done * 1000000ULL) / (uint64_t) elapsed / 1024ULL);
    } else {
      snprintf(s_error, sizeof(s_error), "write %u/%u", (unsigned) done, (unsigned) total);
    }
  } else {
    snprintf(s_error, sizeof(s_error), "write open failed");
  }

  file = fopen(path, "rb");
  if (file) {
    const int64_t started = esp_timer_get_time();
    uint32_t done = 0;
    while (done < total) {
      size_t want = total - done;
      if (want > sizeof(chunk)) want = sizeof(chunk);
      size_t got = fread(chunk, 1, want, file);
      if (got == 0) break;
      done += (uint32_t) got;
    }
    const int64_t elapsed = esp_timer_get_time() - started;
    fclose(file);
    if (done == total && elapsed > 0) {
      s_read_kbps = (uint32_t) (((uint64_t) done * 1000000ULL) / (uint64_t) elapsed / 1024ULL);
    }
  }
  unlink(path);
  ESP_LOGI(TAG, "TF probe: write %u KiB/s, read %u KiB/s",
           (unsigned) s_write_kbps, (unsigned) s_read_kbps);
}

/* Raw sector read straight through the SDMMC driver, bypassing FATFS. If this
 * is fast while the FAT probe is slow, the bottleneck is the 4 KiB FAT sector
 * setting rather than the card. Reads only; nothing on the card changes. */
static uint32_t probe_raw_read_kbps(void) {
  if (!s_card) return 0;
  const size_t sector_size = s_card->csd.sector_size ? s_card->csd.sector_size : 512;
  const int sectors_per_call = 32;                 /* 16 KiB at 512 B */
  /* Only needed during the one-time probe: return DMA-capable internal RAM
   * immediately afterwards so games and audio can use it. */
  if (sector_size > 1024U) return 0;
  uint8_t *buf = heap_caps_malloc((size_t)sectors_per_call * sector_size,
                                  MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
  if (!buf) return 0;
  const int calls = 16;                            /* 256 KiB total */
  const int64_t started = esp_timer_get_time();
  size_t done = 0;
  bool ok = true;
  for (int i = 0; i < calls; i += 1) {
    if (sdmmc_read_sectors(s_card, buf, 4096 + (size_t) i * sectors_per_call,
                           sectors_per_call) != ESP_OK) { ok = false; break; }
    done += (size_t) sectors_per_call * sector_size;
  }
  heap_caps_free(buf);
  const int64_t elapsed = esp_timer_get_time() - started;
  if (!ok || !done || elapsed <= 0) return 0;
  return (uint32_t) (((uint64_t) done * 1000000ULL) / (uint64_t) elapsed / 1024ULL);
}

/* Shared mount path for init and reformat: slot 0 + LDO rail + 4-bit bus. */
static bool mount_card(void) {
  sdmmc_host_t host = SDMMC_HOST_DEFAULT();
  host.slot = SDMMC_HOST_SLOT_0;
  host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;  /* 40 MHz */

  /* Slot 0 IO rail comes from the on-chip LDO (channel 4) on this board. */
  sd_pwr_ctrl_ldo_config_t ldo_cfg = { .ldo_chan_id = SD_LDO_CHANNEL };
  esp_err_t err = sd_pwr_ctrl_new_on_chip_ldo(&ldo_cfg, &s_pwr);
  if (err == ESP_OK && s_pwr) {
    host.pwr_ctrl_handle = s_pwr;
  } else {
    ESP_LOGW(TAG, "on-chip LDO %d unavailable: %s", SD_LDO_CHANNEL, esp_err_to_name(err));
    s_pwr = NULL;
  }

  sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
  slot.width = 4;
  slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

  esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
    .format_if_mount_failed = false,
    .max_files = SD_MAX_FILES,
    .allocation_unit_size = SD_ALLOCATION_UNIT,
  };

  err = ESP_FAIL;
  for (int attempt = 0; attempt < 3 && err != ESP_OK; attempt += 1) {
    if (attempt) {
      card_power(false);
      vTaskDelay(pdMS_TO_TICKS(150));
    }
    card_power(true);
    vTaskDelay(pdMS_TO_TICKS(150));
    err = esp_vfs_fat_sdmmc_mount(PET_P4_SD_MOUNT_POINT, &host, &slot, &mount_cfg, &s_card);
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "TF mount attempt %d failed: %s", attempt + 1, esp_err_to_name(err));
    }
  }
  if (err != ESP_OK) {
    snprintf(s_error, sizeof(s_error), "%s", esp_err_to_name(err));
    ESP_LOGW(TAG, "no usable TF card (%s); flash appearance slots stay active", s_error);
    s_card = NULL;
    if (s_pwr) {
      sd_pwr_ctrl_del_on_chip_ldo(s_pwr);
      s_pwr = NULL;
    }
    return false;
  }
  return true;
}

bool pet_p4_sd_init(void) {
  if (!lock_acquire()) return false;
  if (s_attempted) {
    const bool mounted = s_mounted;
    lock_release();
    return mounted;
  }
  s_attempted = true;

  if (!mount_card()) {
    card_power(false);
    lock_release();
    return false;
  }

  s_mounted = true;
  s_capacity = s_card && s_card->csd.capacity
    ? (uint64_t) s_card->csd.capacity * s_card->csd.sector_size
    : 0;
  uint64_t total = 0;
  uint64_t free_bytes = 0;
  if (esp_vfs_fat_info(PET_P4_SD_MOUNT_POINT, &total, &free_bytes) == ESP_OK) {
    if (total) s_capacity = total;
    s_free = free_bytes;
  }
  ESP_LOGI(TAG, "TF card mounted at %s (%llu MiB total, %llu MiB free)",
           PET_P4_SD_MOUNT_POINT,
           (unsigned long long) (s_capacity >> 20),
           (unsigned long long) (s_free >> 20));
  s_raw_read_kbps = probe_raw_read_kbps();
  probe_speed();
  ESP_LOGI(TAG, "TF raw sector read %u KiB/s", (unsigned) s_raw_read_kbps);
  lock_release();
  return true;
}

bool pet_p4_sd_retry(void) {
  if (!lock_acquire()) return false;
  if (s_mounted) { lock_release(); return true; }
  s_attempted = false;
  lock_release();
  return pet_p4_sd_init();
}

bool pet_p4_sd_ready(void) {
  return s_attempted;
}

/* Destructive reformat: unmount → FAT32 f_mkfs → mount. The caller must close
 * every TF file first (card source, staged writer) and gate this behind an
 * explicit confirmation from the desktop. */
bool pet_p4_sd_reformat(char *error, size_t error_size) {
  if (!lock_acquire()) {
    snprintf(error, error_size, "sd lock unavailable");
    return false;
  }
  if (!s_card) {
    snprintf(error, error_size, "sd card is not mounted");
    lock_release();
    return false;
  }
  esp_err_t err = esp_vfs_fat_sdcard_unmount(PET_P4_SD_MOUNT_POINT, s_card);
  s_card = NULL;
  s_mounted = false;
  s_capacity = 0;
  s_free = 0;
  s_read_kbps = 0;
  s_write_kbps = 0;
  s_raw_read_kbps = 0;
  if (err != ESP_OK) {
    snprintf(error, error_size, "sd unmount failed: %s", esp_err_to_name(err));
    lock_release();
    return false;
  }
  if (s_pwr) {
    sd_pwr_ctrl_del_on_chip_ldo(s_pwr);
    s_pwr = NULL;
  }
  card_power(false);
  vTaskDelay(pdMS_TO_TICKS(150));
  card_power(true);
  vTaskDelay(pdMS_TO_TICKS(150));

  static uint8_t work[4096];  /* FF_MAX_SS; kept off the caller stack */
  MKFS_PARM opt = {
    .fmt = FM_FAT32,
    .au_size = SD_ALLOCATION_UNIT,
  };
  FRESULT fr = f_mkfs(PET_P4_SD_MOUNT_POINT, &opt, work, sizeof(work));
  if (fr != FR_OK) {
    snprintf(error, error_size, "f_mkfs failed: %d", (int) fr);
    ESP_LOGW(TAG, "TF format failed: %d", (int) fr);
    card_power(false);
    lock_release();
    return false;
  }

  if (!mount_card()) {
    snprintf(error, error_size, "sd remount after format failed: %s", s_error);
    card_power(false);
    lock_release();
    return false;
  }
  s_mounted = true;
  s_capacity = s_card && s_card->csd.capacity
    ? (uint64_t) s_card->csd.capacity * s_card->csd.sector_size
    : 0;
  uint64_t total = 0;
  uint64_t free_bytes = 0;
  if (esp_vfs_fat_info(PET_P4_SD_MOUNT_POINT, &total, &free_bytes) == ESP_OK) {
    if (total) s_capacity = total;
    s_free = free_bytes;
  }
  s_error[0] = '\0';
  ESP_LOGI(TAG, "TF card reformatted: %llu MiB total, %llu MiB free",
           (unsigned long long) (s_capacity >> 20),
           (unsigned long long) (s_free >> 20));
  lock_release();
  return true;
}

bool pet_p4_sd_mounted(void) {
  return s_mounted;
}

uint64_t pet_p4_sd_capacity_bytes(void) {
  return s_mounted ? s_capacity : 0;
}

uint64_t pet_p4_sd_free_bytes(void) {
  if (!s_mounted) return 0;
  uint64_t total = 0;
  uint64_t free_bytes = 0;
  if (esp_vfs_fat_info(PET_P4_SD_MOUNT_POINT, &total, &free_bytes) == ESP_OK) {
    s_free = free_bytes;
  }
  return s_free;
}

uint32_t pet_p4_sd_read_kbps(void) {
  return s_mounted ? s_read_kbps : 0;
}

uint32_t pet_p4_sd_write_kbps(void) {
  return s_mounted ? s_write_kbps : 0;
}

const char *pet_p4_sd_mount_point(void) {
  return PET_P4_SD_MOUNT_POINT;
}

const char *pet_p4_sd_error(void) {
  return s_error;
}

uint32_t pet_p4_sd_raw_read_kbps(void) {
  return s_mounted ? s_raw_read_kbps : 0;
}

int pet_p4_sd_bus_width(void) {
  return s_card ? s_card->log_bus_width : 0;
}

uint32_t pet_p4_sd_real_freq_khz(void) {
  return s_card ? (uint32_t) s_card->real_freq_khz : 0;
}
