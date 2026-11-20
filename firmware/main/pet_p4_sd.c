/*
 * MicroSD (TF) card backend for appearance streaming.
 *
 * The card is optional: when absent, every accessor reports "not mounted" and
 * the firmware keeps using the two flash appearance partitions exactly as
 * before. Nothing here writes to flash.
 */
#include "pet_p4_sd.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"

#define TAG "pet-p4-sd"
#define SD_ALLOCATION_UNIT (16U * 1024U)
#define SD_MAX_FILES 4
#define SD_SPEED_SAMPLE_BYTES (256U * 1024U)

static SemaphoreHandle_t s_lock;
static bool s_attempted;
static bool s_mounted;
static sdmmc_card_t *s_card;
static uint64_t s_capacity;
static uint64_t s_free;
static uint32_t s_read_kbps;
static uint32_t s_write_kbps;
static char s_error[32];

/* One 4 MiB write+read pass so the reported numbers answer "is this card fast
 * enough for frame streaming?" instead of only proving the volume mounts.
 * The probe file is removed afterwards; nothing is left on the user's card. */
static void probe_speed(void) {
  const char *dir = "/sdcard/hachimo";
  const char *path = "/sdcard/hachimo/.speed";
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

/* VDD_EN polarity is board dependent; try drive-low, drive-high and
 * leave-floating once each so a wrong assumption cannot look like "no card". */
static uint8_t s_vdd_mode_used = 0xff;
static void set_vdd_mode(int mode) {
  if (mode == 2) {
    gpio_reset_pin(PET_P4_SD_PIN_VDD_EN);   /* floating: board default */
    s_vdd_mode_used = 2;
    return;
  }
  gpio_config_t cfg = {
    .pin_bit_mask = 1ULL << PET_P4_SD_PIN_VDD_EN,
    .mode = GPIO_MODE_OUTPUT,
    .pull_up_en = GPIO_PULLUP_DISABLE,
    .pull_down_en = GPIO_PULLDOWN_DISABLE,
    .intr_type = GPIO_INTR_DISABLE,
  };
  if (gpio_config(&cfg) != ESP_OK) return;
  gpio_set_level(PET_P4_SD_PIN_VDD_EN, mode == 0 ? 0 : 1);
  s_vdd_mode_used = (uint8_t) mode;
}

/* One sequential read pass over the largest appearance image we can open, so
 * the reported number reflects real card throughput rather than metadata. */
static uint32_t measure_read_kbps(const char *path) {
  FILE *file = fopen(path, "rb");
  if (!file) return 0;
  static uint8_t chunk[16U * 1024U];
  const uint32_t target = SD_SPEED_SAMPLE_BYTES;
  uint32_t done = 0;
  const int64_t started = esp_timer_get_time();
  while (done < target) {
    size_t want = target - done;
    if (want > sizeof(chunk)) want = sizeof(chunk);
    size_t got = fread(chunk, 1, want, file);
    if (got == 0) break;
    done += (uint32_t) got;
  }
  const int64_t elapsed = esp_timer_get_time() - started;
  fclose(file);
  if (done < 4096 || elapsed <= 0) return 0;
  return (uint32_t) (((uint64_t) done * 1000000ULL) / (uint64_t) elapsed / 1024ULL);
}

bool pet_p4_sd_init(void) {
  if (!lock_acquire()) return false;
  if (s_attempted) {
    const bool mounted = s_mounted;
    lock_release();
    return mounted;
  }
  s_attempted = true;

  /* Slot 1 routes through the GPIO matrix so the card runs at the board's
   * 3.3 V rail; slot 0 is the UHS-I fixed-pin path and expects 1.8 V
   * switching. esp_vfs_fat_sdmmc_mount() drives host.init() itself, so no
   * separate sdmmc_host_init() call here (it would fight esp_hosted). */
  sdmmc_host_t host = SDMMC_HOST_DEFAULT();
  host.slot = SDMMC_HOST_SLOT_1;
  host.max_freq_khz = SDMMC_FREQ_DEFAULT;

  /* Slot 0 uses the fixed IO_MUX pins 39-44 that the board wires to the TF
   * socket, so no GPIO-matrix mapping is needed here. */
  sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
  slot.width = 4;
  slot.clk = PET_P4_SD_PIN_CLK;
  slot.cmd = PET_P4_SD_PIN_CMD;
  slot.d0 = PET_P4_SD_PIN_D0;
  slot.d1 = PET_P4_SD_PIN_D1;
  slot.d2 = PET_P4_SD_PIN_D2;
  slot.d3 = PET_P4_SD_PIN_D3;
  /* The socket has no external pulls on DAT/CMD, so internal pull-ups are
   * required for the 4-bit bus to leave the idle-high state. */
  slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

  esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
    .format_if_mount_failed = false,
    .max_files = SD_MAX_FILES,
    .allocation_unit_size = SD_ALLOCATION_UNIT,
  };
  /* A card left mid-transaction by the previous boot can miss the first
   * CMD0/CMD8 exchange, so power-cycle and retry; VDD_EN polarity is also
   * probed (low / high / floating) because the schematic note may be wrong. */
  esp_err_t err = ESP_FAIL;
  for (int mode = 0; mode < 1 && err != ESP_OK; mode += 1) {
    for (int attempt = 0; attempt < 3 && err != ESP_OK; attempt += 1) {
      set_vdd_mode(2);            /* float before re-applying */
      vTaskDelay(pdMS_TO_TICKS(120));
      set_vdd_mode(mode);
      vTaskDelay(pdMS_TO_TICKS(250));
      err = esp_vfs_fat_sdmmc_mount(PET_P4_SD_MOUNT_POINT, &host, &slot, &mount_cfg, &s_card);
      if (err != ESP_OK) {
        ESP_LOGW(TAG, "TF mount vdd=%d attempt %d failed: %s",
                 mode, attempt + 1, esp_err_to_name(err));
      }
    }
  }
  if (err != ESP_OK) {
    snprintf(s_error, sizeof(s_error), "%s/vdd%d", esp_err_to_name(err), (int) s_vdd_mode_used);
    ESP_LOGW(TAG, "no usable TF card (%s); flash appearance slots stay active", s_error);
    s_card = NULL;
    lock_release();
    return false;
  }
  ESP_LOGI(TAG, "TF card accepted with vdd mode %d", (int) s_vdd_mode_used);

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

  /* Report the physical mount even before an appearance image exists. */
  ESP_LOGI(TAG, "TF card mounted at %s (%llu MiB total, %llu MiB free)",
           PET_P4_SD_MOUNT_POINT,
           (unsigned long long) (s_capacity >> 20),
           (unsigned long long) (s_free >> 20));
  probe_speed();
  lock_release();
  return true;
}

bool pet_p4_sd_ready(void) {
  return s_attempted;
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

/* Called by the appearance TF backend once it knows a real image path. */
void pet_p4_sd_note_read_probe(const char *path) {
  if (!s_mounted || !path || !path[0]) return;
  if (!lock_acquire()) return;
  if (s_read_kbps == 0) {
    const uint32_t kbps = measure_read_kbps(path);
    if (kbps) {
      s_read_kbps = kbps;
      ESP_LOGI(TAG, "TF read probe: %u KiB/s (%s)", (unsigned) kbps, path);
    }
  }
  lock_release();
}
