/*
 * [Input] Waveshare ESP32-P4-WIFI6-DB microSD slot (SDMMC slot 0, 4-bit) and
 *         an optional FAT-formatted card.
 * [Output] A mounted /sdcard VFS plus card capacity/free/read-speed status.
 * [Pos] Optional appearance storage backend; flash appearance0/1 remain the
 *       default and are never touched by this module.
 * [Sync] If this file changes, update protocol.md and firmware/.folder.md.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Board wiring (docs.waveshare.net/ESP32-P4-WIFI6-DB): TF card on SDMMC 4-bit.
 * VDD_EN is active-low, so the card is unpowered until init drives it low. */
#define PET_P4_SD_PIN_D0 39
#define PET_P4_SD_PIN_D1 40
#define PET_P4_SD_PIN_D2 41
#define PET_P4_SD_PIN_D3 42
#define PET_P4_SD_PIN_CLK 43
#define PET_P4_SD_PIN_CMD 44
#define PET_P4_SD_PIN_VDD_EN 45
#define PET_P4_SD_MOUNT_POINT "/sdcard"

/* Idempotent. Returns false when no card is present or the FAT volume cannot
 * be mounted; a failed attempt is remembered so boot is not retried in a loop. */
bool pet_p4_sd_init(void);
/* Retry a previously failed mount without formatting or replacing files. */
bool pet_p4_sd_retry(void);
bool pet_p4_sd_mounted(void);
/* Unmount, FAT32-format the card, and mount it again. Destructive: every
 * caller must gate the request behind an explicit confirmation. */
bool pet_p4_sd_reformat(char *error, size_t error_size);
/* Total/free bytes of the mounted volume, 0 when unavailable. */
uint64_t pet_p4_sd_capacity_bytes(void);
uint64_t pet_p4_sd_free_bytes(void);
/* Sequential read throughput measured once after mount over the first
 * appearance file, in KiB/s; 0 when nothing measurable exists yet. */
uint32_t pet_p4_sd_read_kbps(void);
/* Sequential write throughput from the same one-shot probe, KiB/s. */
uint32_t pet_p4_sd_write_kbps(void);
const char *pet_p4_sd_mount_point(void);
/* Last mount failure reason (esp_err_to_name), empty when mounted or untried. */
const char *pet_p4_sd_error(void);
/* Negotiated bus width (1/4/8) and real clock in kHz, 0 when not mounted. */
int pet_p4_sd_bus_width(void);
uint32_t pet_p4_sd_real_freq_khz(void);
/* Raw 16 KiB sector reads bypassing FATFS, KiB/s. */
uint32_t pet_p4_sd_raw_read_kbps(void);
/* False only when init has not run yet; a missing card stays "ready". */
bool pet_p4_sd_ready(void);

#ifdef __cplusplus
}
#endif
