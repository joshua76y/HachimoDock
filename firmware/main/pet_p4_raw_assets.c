/*
 * [Input] P4 MJPEG/H.264 transaction chunks plus the `appearance` data partition.
 * [Output] Sequential raw-flash writes and a commit-last 4KiB lookup header for slot 1.
 * [Pos] High-throughput appearance storage backend for ESP32-P4.
 * [Sync] If this file changes, update protocol.md and firmware/.folder.md.
 */

#include "pet_p4_raw_assets.h"

#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "esp_attr.h"
#include "esp_partition.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sys/stat.h"

#include "pet_p4_sd.h"

#define PET_P4_RAW_SLOT_COUNT 2
#define PET_P4_RAW_HEADER_BYTES 4096U
#define PET_P4_RAW_HEADER_VERSION 1U
#define PET_P4_RAW_HEADER_ENTRY_OFFSET 88U
#define PET_P4_RAW_HEADER_ENTRY_BYTES 24U
#define PET_P4_RAW_MAX_FILES 32U
#define PET_P4_RAW_PACK_ID_BYTES 64U
#define PET_P4_RAW_ERASE_BYTES 4096U
// esp_flash uses a 64 KiB block erase only for block-aligned ranges of at
// least 64 KiB; smaller slices fall back to 4 KiB sector erases (~16x the
// commands, ~14 s before a 1.9 MB appearance transfer could start).
#define PET_P4_RAW_ERASE_BLOCK_BYTES (64U * 1024U)

static const unsigned char PET_P4_RAW_MAGIC[8] = {
  'P', '4', 'R', 'A', 'W', '0', '1', '\0'
};

typedef struct {
  unsigned long long path_hash;
  uint32_t offset;
  uint32_t size;
  unsigned long long checksum;
} pet_p4_raw_entry_t;

typedef struct {
  bool prepared;
  uint32_t cursor;
  unsigned int entry_count;
  pet_p4_raw_entry_t entries[PET_P4_RAW_MAX_FILES];
  bool file_active;
  char file_path[128];
  uint32_t file_offset;
  unsigned long long file_size;
  unsigned long long file_checksum;
  uint32_t next_chunk_index;
  bool last_chunk_valid;
  uint32_t last_chunk_index;
  uint32_t last_chunk_size;
  unsigned long long last_chunk_checksum;
} pet_p4_raw_transfer_t;

typedef struct {
  bool attempted;
  bool valid;
  char pack_id[PET_P4_RAW_PACK_ID_BYTES + 1U];
  uint32_t data_end;
  unsigned int entry_count;
  pet_p4_raw_entry_t entries[PET_P4_RAW_MAX_FILES];
} pet_p4_raw_cache_t;

static const esp_partition_t *g_partitions[PET_P4_RAW_SLOT_COUNT];
static pet_p4_raw_transfer_t g_transfer;
static pet_p4_raw_cache_t g_caches[PET_P4_RAW_SLOT_COUNT];
static portMUX_TYPE g_raw_cache_mux = portMUX_INITIALIZER_UNLOCKED;
static uint64_t g_cache_epochs[PET_P4_RAW_SLOT_COUNT];
static bool g_cache_loading[PET_P4_RAW_SLOT_COUNT];
static bool g_cache_mutating[PET_P4_RAW_SLOT_COUNT];

static void set_error(char *error, size_t error_size, const char *message) {
  if (!error || error_size == 0) return;
  snprintf(error, error_size, "%s", message ? message : "raw appearance storage failed");
}

static unsigned long long fnv1a64_update(
  unsigned long long hash,
  const unsigned char *bytes,
  size_t len
) {
  for (size_t i = 0; i < len; i += 1) {
    hash ^= (unsigned long long) bytes[i];
    hash *= 0x00000100000001b3ULL;
  }
  return hash;
}

static unsigned long long path_hash(const char *logical_path) {
  return fnv1a64_update(
    0xcbf29ce484222325ULL,
    (const unsigned char *) logical_path,
    strlen(logical_path)
  );
}

static void put_u32(unsigned char *out, uint32_t value) {
  out[0] = (unsigned char) (value & 0xffU);
  out[1] = (unsigned char) ((value >> 8U) & 0xffU);
  out[2] = (unsigned char) ((value >> 16U) & 0xffU);
  out[3] = (unsigned char) ((value >> 24U) & 0xffU);
}

static uint32_t get_u32(const unsigned char *in) {
  return ((uint32_t) in[0])
       | ((uint32_t) in[1] << 8U)
       | ((uint32_t) in[2] << 16U)
       | ((uint32_t) in[3] << 24U);
}

static void put_u64(unsigned char *out, unsigned long long value) {
  for (unsigned int i = 0; i < 8U; i += 1U) {
    out[i] = (unsigned char) ((value >> (i * 8U)) & 0xffULL);
  }
}

static unsigned long long get_u64(const unsigned char *in) {
  unsigned long long value = 0;
  for (unsigned int i = 0; i < 8U; i += 1U) {
    value |= (unsigned long long) in[i] << (i * 8U);
  }
  return value;
}

static const esp_partition_t *raw_partition_for_slot(int slot) {
  static const char *labels[PET_P4_RAW_SLOT_COUNT] = {
    "appearance0",
    "appearance1",
  };
  if (slot < 0 || slot >= PET_P4_RAW_SLOT_COUNT) return NULL;
  portENTER_CRITICAL(&g_raw_cache_mux);
  const esp_partition_t *partition = g_partitions[slot];
  portEXIT_CRITICAL(&g_raw_cache_mux);
  if (!partition) {
    partition = esp_partition_find_first(
      ESP_PARTITION_TYPE_DATA,
      ESP_PARTITION_SUBTYPE_ANY,
      labels[slot]
    );
    portENTER_CRITICAL(&g_raw_cache_mux);
    if (!g_partitions[slot]) g_partitions[slot] = partition;
    partition = g_partitions[slot];
    portEXIT_CRITICAL(&g_raw_cache_mux);
  }
  return partition;
}

static const esp_partition_t *raw_partition(void) {
  return raw_partition_for_slot(PET_P4_RAW_APPEARANCE_SLOT);
}

/* ---- TF-backed slot 1 ---------------------------------------------------
 * When a card image is open, slot 1 reads the same 4 KiB header + appended
 * stream layout from /sdcard instead of the flash partition. Nothing else in
 * the pipeline changes: locate/stat/read keep their signatures, and closing
 * the source restores the flash partition byte-for-byte. */
#define PET_P4_TF_DIR "/sdcard/hachimo"
#define PET_P4_TF_APP_DIR "/sdcard/hachimo/APPEAR"
#define PET_P4_TF_NAME_BYTES 8U   /* 8.3 FAT: pack id truncated to 8 hex */
#define PET_P4_TF_IO_CHUNK 32768U
/* FATFS/SDMMC can keep the current core in one large read long enough to miss
 * the P4's 300 ms interrupt-watchdog rendezvous.  This is deliberately below
 * the renderer's 16 KiB raw-read contract and yields between physical reads. */
#define PET_P4_TF_READ_SLICE 16384U
/* Staged writes cache the whole image in PSRAM; bound it like a flash slot. */
#define PET_P4_TF_WRITE_MAX_BYTES (8U * 1024U * 1024U)
#define PET_P4_TF_MANIFEST_MAX 12288U

static FILE *g_tf;
static char g_tf_pack[PET_P4_RAW_PACK_ID_BYTES + 1U];
static size_t g_tf_size;
static bool g_tf_active;
static bool s_tf_last_ok;
static char s_tf_last_error[64];
static SemaphoreHandle_t g_tf_mux;

/* Staged image writer for the PC gallery transfer. The whole image is cached
 * in PSRAM: per-chunk ACKs return immediately without touching the card, and
 * the commit does ONE sequential large-block write (the only write mode these
 * cards survive; interleaved small writes wedge them after a few hundred KiB). */
static unsigned char *g_tf_write_data;
/* Staging is RAM-only until commit.  Do not use a fake FILE* as a liveness
 * marker: abort paths legitimately call cleanup, and fclose() on that marker
 * turns a recoverable lost UART ACK into a board reset. */
static bool g_tf_write_active;
static char g_tf_write_final[96];
static char g_tf_write_tmp[96];
static char g_tf_write_pack[PET_P4_RAW_PACK_ID_BYTES + 1U];
static uint32_t g_tf_write_total;
static uint32_t g_tf_write_received;
static uint32_t g_tf_write_next_index;
static uint32_t g_tf_write_last_len;
static unsigned long long g_tf_write_checksum;
/* 12 KiB staging buffers live in external RAM: internal static memory is
 * budgeted to 384 KiB and the protocol stack cannot spare it. */
static EXT_RAM_BSS_ATTR char g_tf_write_manifest[PET_P4_TF_MANIFEST_MAX];

static bool tf_lock(void) {
  if (!g_tf_mux) {
    g_tf_mux = xSemaphoreCreateMutex();
    if (!g_tf_mux) return false;
  }
  return xSemaphoreTake(g_tf_mux, portMAX_DELAY) == pdTRUE;
}

static void tf_record(bool ok, const char *message) {
  s_tf_last_ok = ok;
  snprintf(s_tf_last_error, sizeof(s_tf_last_error), "%s", ok ? "" : (message ? message : "failed"));
}

static void tf_unlock(void) {
  if (g_tf_mux) xSemaphoreGive(g_tf_mux);
}

static bool tf_slot_active(int slot) {
  return slot == PET_P4_RAW_APPEARANCE_SLOT && g_tf_active && g_tf;
}

static uint64_t source_size(int slot) {
  if (tf_slot_active(slot)) return (uint64_t) g_tf_size;
  const esp_partition_t *partition = raw_partition_for_slot(slot);
  return partition ? (uint64_t) partition->size : 0;
}

static bool source_read(int slot, uint32_t offset, void *out, size_t len) {
  if (!out || len == 0) return false;
  if (tf_slot_active(slot)) {
    if (!tf_lock()) return false;
    bool ok = g_tf && (uint64_t) offset + len <= (uint64_t) g_tf_size
      && fseek(g_tf, (long) offset, SEEK_SET) == 0;
    size_t done = 0;
    while (ok && done < len) {
      size_t want = len - done;
      if (want > PET_P4_TF_READ_SLICE) want = PET_P4_TF_READ_SLICE;
      if (fread((unsigned char *) out + done, 1, want, g_tf) != want) {
        ok = false;
        break;
      }
      done += want;
      if (done < len) vTaskDelay(1);
    }
    tf_unlock();
    return ok;
  }
  const esp_partition_t *partition = raw_partition_for_slot(slot);
  return partition && esp_partition_read(partition, offset, out, len) == ESP_OK;
}

static void tf_path_for(const char *pack_id, char *out, size_t out_size) {
  unsigned i = 0;
  for (; i < PET_P4_TF_NAME_BYTES && i < out_size; i += 1) {
    char ch = pack_id[i];
    out[i] = (ch >= 'a' && ch <= 'f') ? (char) (ch - 'a' + 'A') : ch;
  }
  snprintf(out + i, out_size - i, ".RAW");
}

/* The card copy of a desktop-built pack carries its manifest alongside the
 * raw image: <pack8>.MAN. Asset activation needs it, because the SPIFFS-side
 * manifest/ready-marker files only describe the last pack transferred over
 * the wire — without it a card copy can never pass prepare_asset_activation. */
static bool pack_id_is_valid(const char *pack_id);

bool pet_p4_raw_assets_tf_manifest_path(const char *pack_id, char *out, size_t out_size) {
  char name[16];
  size_t stem;
  if (!pack_id_is_valid(pack_id)) return false;
  tf_path_for(pack_id, name, sizeof(name));
  stem = strlen(name) - strlen(".RAW");
  if (stem + 5U >= out_size) return false;
  memcpy(out, PET_P4_TF_APP_DIR "/", strlen(PET_P4_TF_APP_DIR "/"));
  memcpy(out + strlen(PET_P4_TF_APP_DIR "/"), name, stem);
  memcpy(out + strlen(PET_P4_TF_APP_DIR "/") + stem, ".MAN", 5U);
  return true;
}

bool pet_p4_raw_assets_tf_manifest_write(const char *pack_id, const char *manifest) {
  char path[96];
  FILE *file;
  size_t len;
  if (!pack_id_is_valid(pack_id) || !manifest || !manifest[0]) return false;
  len = strlen(manifest);
  if (len > PET_P4_TF_MANIFEST_MAX) return false;
  if (!pet_p4_raw_assets_tf_manifest_path(pack_id, path, sizeof(path))) return false;
  mkdir(PET_P4_TF_DIR, 0777);
  mkdir(PET_P4_TF_APP_DIR, 0777);
  file = fopen(path, "wb");
  if (!file) return false;
  bool ok = fwrite(manifest, 1, len, file) == len;
  if (fclose(file) != 0) ok = false;
  return ok;
}

bool pet_p4_raw_assets_tf_manifest_read(const char *pack_id, char *out, size_t out_size) {
  char path[96];
  FILE *file;
  size_t len;
  if (!out || out_size < 2) return false;
  if (!pet_p4_raw_assets_tf_manifest_path(pack_id, path, sizeof(path))) return false;
  file = fopen(path, "rb");
  if (!file) return false;
  len = fread(out, 1, out_size - 1, file);
  bool ok = !ferror(file) && fgetc(file) == EOF && !ferror(file) && len > 0;
  if (fclose(file) != 0) ok = false;
  out[ok ? len : 0] = '\0';
  return ok;
}

static uint32_t align_up(uint32_t value, uint32_t alignment) {
  return (value + alignment - 1U) & ~(alignment - 1U);
}

static bool parse_chunk_index(const char *text, uint32_t *out) {
  char *end = NULL;
  unsigned long value;
  if (!text || !text[0] || !out) return false;
  errno = 0;
  value = strtoul(text, &end, 10);
  if (errno != 0 || !end || *end != '\0' || value > UINT32_MAX) return false;
  *out = (uint32_t) value;
  return true;
}

static bool erase_range_yielding(
  const esp_partition_t *partition,
  uint32_t offset,
  uint32_t size
) {
  uint32_t erased = 0;
  while (erased < size) {
    uint32_t remaining = size - erased;
    // Slice on absolute flash block boundaries so every full slice is one
    // aligned 64 KiB block erase; only unaligned head/tail use sectors.
    uint32_t absolute = partition->address + offset + erased;
    uint32_t to_boundary = PET_P4_RAW_ERASE_BLOCK_BYTES
      - (absolute % PET_P4_RAW_ERASE_BLOCK_BYTES);
    uint32_t slice = remaining < to_boundary ? remaining : to_boundary;
    if (esp_partition_erase_range(partition, offset + erased, slice) != ESP_OK) {
      return false;
    }
    erased += slice;
    vTaskDelay(pdMS_TO_TICKS(2));
  }
  return true;
}

static bool pack_id_is_valid(const char *pack_id) {
  if (!pack_id || strlen(pack_id) != PET_P4_RAW_PACK_ID_BYTES) return false;
  for (size_t i = 0; i < PET_P4_RAW_PACK_ID_BYTES; i += 1) {
    char ch = pack_id[i];
    if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return false;
  }
  return true;
}

static void invalidate_cache_locked(int slot) {
  g_cache_epochs[slot]++;
  memset(&g_caches[slot], 0, sizeof(g_caches[slot]));
  /* Do not release an in-flight loader: its physical read still owns the one
   * bounded temporary allocation. Its old epoch cannot publish afterwards. */
}

/* Admit one physical header writer per slot. Rejected writers never own or
 * clear the latch. Readers cannot start/publish between invalidation and I/O,
 * including when a failed erase/write leaves a partial header on flash. */
static bool begin_cache_mutation(int slot) {
  if (slot < 0 || slot >= PET_P4_RAW_SLOT_COUNT) return false;
  portENTER_CRITICAL(&g_raw_cache_mux);
  bool admitted = !g_cache_mutating[slot];
  if (admitted) {
    g_cache_mutating[slot] = true;
    invalidate_cache_locked(slot);
  }
  portEXIT_CRITICAL(&g_raw_cache_mux);
  return admitted;
}

static void end_cache_mutation(int slot) {
  portENTER_CRITICAL(&g_raw_cache_mux);
  invalidate_cache_locked(slot);
  g_cache_mutating[slot] = false;
  portEXIT_CRITICAL(&g_raw_cache_mux);
}

void pet_p4_raw_assets_reset_transfer(void) {
  memset(&g_transfer, 0, sizeof(g_transfer));
}

bool pet_p4_raw_assets_available(void) {
  return pet_p4_raw_assets_slot_available(PET_P4_RAW_APPEARANCE_SLOT);
}

unsigned long long pet_p4_raw_assets_capacity_bytes(void) {
  return pet_p4_raw_assets_slot_capacity_bytes(PET_P4_RAW_APPEARANCE_SLOT);
}

bool pet_p4_raw_assets_slot_available(int slot) {
  return raw_partition_for_slot(slot) != NULL;
}

unsigned long long pet_p4_raw_assets_slot_capacity_bytes(int slot) {
  const esp_partition_t *partition = raw_partition_for_slot(slot);
  if (!partition || partition->size <= PET_P4_RAW_HEADER_BYTES) return 0;
  return (unsigned long long) partition->size - PET_P4_RAW_HEADER_BYTES;
}

bool pet_p4_raw_assets_component_media_path(const char *logical_path) {
  static const char *const prefixes[] = {"runtime/samples/", "runtime/clips/", "runtime/big/"};
  if (!logical_path) return false;
  for (unsigned i = 0; i < 3U; i += 1U) if (strncmp(logical_path, prefixes[i], strlen(prefixes[i])) == 0) return true;
  return false;
}

bool pet_p4_raw_assets_supports_path(const char *logical_path) {
  static const char mjpeg_suffix[] = ".mjpg";
  static const char h264_suffix[] = ".h264";
  size_t path_len;
  if (!logical_path) return false;
  path_len = strlen(logical_path);
  return (path_len > sizeof(mjpeg_suffix) - 1U
          && strcmp(
            logical_path + path_len - (sizeof(mjpeg_suffix) - 1U),
            mjpeg_suffix
          ) == 0)
      || (path_len > sizeof(h264_suffix) - 1U
          && strcmp(
            logical_path + path_len - (sizeof(h264_suffix) - 1U),
            h264_suffix
          ) == 0);
}

bool pet_p4_raw_assets_prepare(
  unsigned long long total_bytes,
  char *error,
  size_t error_size
) {
  const esp_partition_t *partition = raw_partition();
  unsigned long long requested;
  uint32_t erase_bytes;
  if (!partition) {
    set_error(error, error_size, "appearance partition not found");
    return false;
  }
  requested = total_bytes > 0
    ? total_bytes + PET_P4_RAW_HEADER_BYTES
    : (unsigned long long) partition->size;
  if (requested > partition->size) {
    set_error(error, error_size, "appearance pack exceeds raw partition capacity");
    return false;
  }
  erase_bytes = align_up((uint32_t) requested, PET_P4_RAW_ERASE_BYTES);
  if (erase_bytes > partition->size) erase_bytes = partition->size;
  if (!begin_cache_mutation(PET_P4_RAW_APPEARANCE_SLOT)) {
    set_error(error, error_size, "appearance partition header is busy");
    return false;
  }
  pet_p4_raw_assets_reset_transfer();
  bool erased = erase_range_yielding(partition, 0, erase_bytes);
  if (erased) {
    g_transfer.prepared = true;
    g_transfer.cursor = PET_P4_RAW_HEADER_BYTES;
  }
  end_cache_mutation(PET_P4_RAW_APPEARANCE_SLOT);
  if (!erased) {
    set_error(error, error_size, "appearance partition erase failed");
    return false;
  }
  return true;
}

bool pet_p4_raw_assets_invalidate(char *error, size_t error_size) {
  const esp_partition_t *partition = raw_partition();
  if (!begin_cache_mutation(PET_P4_RAW_APPEARANCE_SLOT)) {
    set_error(error, error_size, "appearance partition header is busy");
    return false;
  }
  pet_p4_raw_assets_reset_transfer();
  bool erased = !partition || erase_range_yielding(partition, 0, PET_P4_RAW_ERASE_BYTES);
  end_cache_mutation(PET_P4_RAW_APPEARANCE_SLOT);
  if (!erased) {
    set_error(error, error_size, "appearance partition header erase failed");
    return false;
  }
  return true;
}

bool pet_p4_raw_assets_write_chunk(
  const char *logical_path,
  const char *index,
  const unsigned char *data,
  size_t data_len,
  char *error,
  size_t error_size
) {
  const esp_partition_t *partition = raw_partition();
  uint32_t chunk_index;
  unsigned long long chunk_checksum;
  bool starts_file;
  if (!partition || !g_transfer.prepared || !pet_p4_raw_assets_supports_path(logical_path)
      || !index || !data || data_len == 0) {
    set_error(error, error_size, "raw appearance transfer is not prepared");
    return false;
  }
  if (!parse_chunk_index(index, &chunk_index) || chunk_index == UINT32_MAX) {
    set_error(error, error_size, "raw appearance chunk index is invalid");
    return false;
  }
  chunk_checksum = fnv1a64_update(0xcbf29ce484222325ULL, data, data_len);
  if (g_transfer.file_active
      && strcmp(g_transfer.file_path, logical_path) == 0
      && g_transfer.last_chunk_valid
      && chunk_index == g_transfer.last_chunk_index) {
    if (data_len == g_transfer.last_chunk_size
        && chunk_checksum == g_transfer.last_chunk_checksum) {
      return true;
    }
    set_error(error, error_size, "raw appearance duplicate chunk does not match");
    return false;
  }
  starts_file = chunk_index == 0;
  if (starts_file) {
    if (g_transfer.file_active || g_transfer.entry_count >= PET_P4_RAW_MAX_FILES) {
      set_error(error, error_size, "raw appearance file sequence is invalid");
      return false;
    }
    g_transfer.cursor = align_up(g_transfer.cursor, 4U);
    g_transfer.file_active = true;
    snprintf(g_transfer.file_path, sizeof(g_transfer.file_path), "%s", logical_path);
    g_transfer.file_offset = g_transfer.cursor;
    g_transfer.file_size = 0;
    g_transfer.file_checksum = 0xcbf29ce484222325ULL;
    g_transfer.next_chunk_index = 0;
    g_transfer.last_chunk_valid = false;
  } else if (!g_transfer.file_active || strcmp(g_transfer.file_path, logical_path) != 0) {
    set_error(error, error_size, "raw appearance chunk path is out of sequence");
    return false;
  }
  if (chunk_index != g_transfer.next_chunk_index) {
    snprintf(
      error,
      error_size,
      "raw appearance chunk out of sequence expected=%u actual=%u",
      (unsigned int) g_transfer.next_chunk_index,
      (unsigned int) chunk_index
    );
    return false;
  }
  if ((unsigned long long) g_transfer.cursor + data_len > partition->size) {
    set_error(error, error_size, "raw appearance partition is full");
    return false;
  }
  if (esp_partition_write(partition, g_transfer.cursor, data, data_len) != ESP_OK) {
    set_error(error, error_size, "raw appearance partition write failed");
    return false;
  }
  g_transfer.file_checksum = fnv1a64_update(g_transfer.file_checksum, data, data_len);
  g_transfer.file_size += (unsigned long long) data_len;
  g_transfer.cursor += (uint32_t) data_len;
  g_transfer.last_chunk_valid = true;
  g_transfer.last_chunk_index = chunk_index;
  g_transfer.last_chunk_size = (uint32_t) data_len;
  g_transfer.last_chunk_checksum = chunk_checksum;
  g_transfer.next_chunk_index = chunk_index + 1U;
  return true;
}

bool pet_p4_raw_assets_finish_file(
  const char *logical_path,
  unsigned long long expected_size,
  const char *expected_checksum,
  char *error,
  size_t error_size
) {
  char actual_checksum[17];
  pet_p4_raw_entry_t *entry;
  if (!g_transfer.prepared || !g_transfer.file_active || !logical_path
      || strcmp(g_transfer.file_path, logical_path) != 0) {
    set_error(error, error_size, "missing raw appearance file");
    return false;
  }
  snprintf(actual_checksum, sizeof(actual_checksum), "%016llx", g_transfer.file_checksum);
  if (expected_size != g_transfer.file_size
      || (expected_checksum && expected_checksum[0]
          && strcmp(expected_checksum, actual_checksum) != 0)) {
    snprintf(
      error,
      error_size,
      "checksum mismatch expected_size=%llu actual_size=%llu expected=%s actual=%s",
      expected_size,
      g_transfer.file_size,
      expected_checksum ? expected_checksum : "",
      actual_checksum
    );
    return false;
  }
  entry = &g_transfer.entries[g_transfer.entry_count++];
  entry->path_hash = path_hash(logical_path);
  entry->offset = g_transfer.file_offset;
  entry->size = (uint32_t) g_transfer.file_size;
  entry->checksum = g_transfer.file_checksum;
  g_transfer.file_active = false;
  g_transfer.file_path[0] = '\0';
  g_transfer.file_offset = 0;
  g_transfer.file_size = 0;
  g_transfer.file_checksum = 0xcbf29ce484222325ULL;
  g_transfer.next_chunk_index = 0;
  g_transfer.last_chunk_valid = false;
  g_transfer.last_chunk_index = 0;
  g_transfer.last_chunk_size = 0;
  g_transfer.last_chunk_checksum = 0;
  return true;
}

bool pet_p4_raw_assets_commit_observed(
  const char *pack_id,char *error,size_t error_size,bool *may_have_changed
) {
  if (!may_have_changed) {set_error(error,error_size,"missing commit outcome observation");return false;}
  *may_have_changed=false;
  const esp_partition_t *partition = raw_partition();
  unsigned char *header;
  if (!begin_cache_mutation(PET_P4_RAW_APPEARANCE_SLOT)) {
    set_error(error, error_size, "appearance partition header is busy");
    return false;
  }
  if (!partition || !g_transfer.prepared || g_transfer.file_active
      || g_transfer.entry_count == 0 || !pack_id_is_valid(pack_id)) {
    end_cache_mutation(PET_P4_RAW_APPEARANCE_SLOT);
    set_error(error, error_size, "raw appearance commit state is invalid");
    return false;
  }
  header = (unsigned char *) malloc(PET_P4_RAW_HEADER_BYTES);
  if (!header) {
    end_cache_mutation(PET_P4_RAW_APPEARANCE_SLOT);
    set_error(error, error_size, "raw appearance header allocation failed");
    return false;
  }
  memset(header, 0xff, PET_P4_RAW_HEADER_BYTES);
  memcpy(header, PET_P4_RAW_MAGIC, sizeof(PET_P4_RAW_MAGIC));
  put_u32(header + 8U, PET_P4_RAW_HEADER_VERSION);
  put_u32(header + 12U, g_transfer.entry_count);
  put_u32(header + 16U, g_transfer.cursor);
  put_u32(header + 20U, 0U);
  memcpy(header + 24U, pack_id, PET_P4_RAW_PACK_ID_BYTES);
  for (unsigned int i = 0; i < g_transfer.entry_count; i += 1U) {
    unsigned char *encoded = header + PET_P4_RAW_HEADER_ENTRY_OFFSET
                           + i * PET_P4_RAW_HEADER_ENTRY_BYTES;
    put_u64(encoded, g_transfer.entries[i].path_hash);
    put_u32(encoded + 8U, g_transfer.entries[i].offset);
    put_u32(encoded + 12U, g_transfer.entries[i].size);
    put_u64(encoded + 16U, g_transfer.entries[i].checksum);
  }
  *may_have_changed=true;
  if (esp_partition_write(partition, 0, header, PET_P4_RAW_HEADER_BYTES) != ESP_OK) {
    free(header);
    end_cache_mutation(PET_P4_RAW_APPEARANCE_SLOT);
    set_error(error, error_size, "raw appearance header commit failed");
    return false;
  }
  free(header);
  pet_p4_raw_assets_reset_transfer();
  end_cache_mutation(PET_P4_RAW_APPEARANCE_SLOT);
  return true;
}

bool pet_p4_raw_assets_commit(const char *pack_id,char *error,size_t error_size) {
  bool may_have_changed=false;
  return pet_p4_raw_assets_commit_observed(pack_id,error,error_size,&may_have_changed);
}

static bool load_cache(int slot) {
  const esp_partition_t *partition = raw_partition_for_slot(slot);
  pet_p4_raw_cache_t *cache = NULL;
  unsigned char *header;
  uint32_t count;
  uint32_t data_end;
  if (slot < 0 || slot >= PET_P4_RAW_SLOT_COUNT) return false;
  portENTER_CRITICAL(&g_raw_cache_mux);
  bool attempted = g_caches[slot].attempted, valid = g_caches[slot].valid;
  bool loading = g_cache_loading[slot];
  bool mutating = g_cache_mutating[slot];
  uint64_t epoch = g_cache_epochs[slot];
  if (!attempted && !loading && !mutating) g_cache_loading[slot] = true;
  portEXIT_CRITICAL(&g_raw_cache_mux);
  if (mutating) return false;
  if (attempted) return valid;
  if (loading) return false;
  if (!partition) goto complete;
  /* Keep the 4KiB header and <1KiB parsed snapshot off the renderer stack.
   * At most one loader per slot; never allocate or read under the cache mux. */
  _Static_assert(sizeof(pet_p4_raw_cache_t) <= 1024, "raw cache snapshot is bounded");
  cache = calloc(1, sizeof(*cache) + PET_P4_RAW_HEADER_BYTES);
  if (!cache) goto complete;
  cache->attempted = true;
  header = (unsigned char *) (cache + 1);
  if (source_read(slot, 0, header, PET_P4_RAW_HEADER_BYTES) == false
      || memcmp(header, PET_P4_RAW_MAGIC, sizeof(PET_P4_RAW_MAGIC)) != 0
      || get_u32(header + 8U) != PET_P4_RAW_HEADER_VERSION) {
    goto complete;
  }
  count = get_u32(header + 12U);
  data_end = get_u32(header + 16U);
  memcpy(cache->pack_id, header + 24U, PET_P4_RAW_PACK_ID_BYTES);
  cache->pack_id[PET_P4_RAW_PACK_ID_BYTES] = '\0';
  if (count == 0 || count > PET_P4_RAW_MAX_FILES
      || data_end < PET_P4_RAW_HEADER_BYTES || data_end > source_size(slot)
      || !pack_id_is_valid(cache->pack_id)) {
    goto complete;
  }
  for (unsigned int i = 0; i < count; i += 1U) {
    const unsigned char *encoded = header + PET_P4_RAW_HEADER_ENTRY_OFFSET
                                 + i * PET_P4_RAW_HEADER_ENTRY_BYTES;
    pet_p4_raw_entry_t *entry = &cache->entries[i];
    entry->path_hash = get_u64(encoded);
    entry->offset = get_u32(encoded + 8U);
    entry->size = get_u32(encoded + 12U);
    entry->checksum = get_u64(encoded + 16U);
    if (entry->offset < PET_P4_RAW_HEADER_BYTES || entry->size == 0
        || (unsigned long long) entry->offset + entry->size > data_end) {
      memset(cache, 0, sizeof(*cache));
      cache->attempted = true;
      goto complete;
    }
  }
  cache->entry_count = count;
  cache->data_end = data_end;
  cache->valid = true;
complete:
  portENTER_CRITICAL(&g_raw_cache_mux);
  bool current = !g_cache_mutating[slot] && epoch == g_cache_epochs[slot];
  if (current) {
    if (cache) g_caches[slot] = *cache;
    /* An unavailable workspace says nothing about the immutable header. Leave
     * it unattempted so a later read can recover after memory pressure clears. */
  }
  g_cache_loading[slot] = false;
  valid = current && g_caches[slot].valid;
  portEXIT_CRITICAL(&g_raw_cache_mux);
  free(cache);
  return valid;
}

bool pet_p4_raw_assets_committed_pack_id(char *out, size_t out_size) {
  return pet_p4_raw_assets_committed_pack_id_for_slot(
    PET_P4_RAW_APPEARANCE_SLOT,
    out,
    out_size
  );
}

bool pet_p4_raw_assets_committed_pack_id_for_slot(
  int slot,
  char *out,
  size_t out_size
) {
  if (!out || out_size < PET_P4_RAW_PACK_ID_BYTES + 1U || !load_cache(slot)) return false;
  portENTER_CRITICAL(&g_raw_cache_mux);
  bool valid = g_caches[slot].valid;
  if (valid) memcpy(out, g_caches[slot].pack_id, PET_P4_RAW_PACK_ID_BYTES + 1U);
  portEXIT_CRITICAL(&g_raw_cache_mux);
  return valid;
}

bool pet_p4_raw_assets_read_all(
  const char *logical_path,
  unsigned char *out,
  size_t expected_size
) {
  return pet_p4_raw_assets_read_all_from_slot(
    PET_P4_RAW_APPEARANCE_SLOT,
    logical_path,
    out,
    expected_size
  );
}

bool pet_p4_raw_assets_read_all_from_slot(
  int slot,
  const char *logical_path,
  unsigned char *out,
  size_t expected_size
) {
  uint32_t offset;
  if (slot < 0 || slot >= PET_P4_RAW_SLOT_COUNT
      || !logical_path || !out || expected_size == 0
      || !pet_p4_raw_assets_locate(slot, logical_path, expected_size, &offset)) {
    return false;
  }
  return source_read(slot, offset, out, expected_size);
}

bool pet_p4_raw_assets_stat_for_slot(int slot,const char *pack,const char *path,
    size_t expected_size,uint32_t *size,unsigned long long *checksum){
  if(slot<0||slot>=PET_P4_RAW_SLOT_COUNT||!pack||strlen(pack)!=64U
      ||!path||!path[0]||!expected_size||!size||!checksum||!load_cache(slot))return false;
  unsigned long long hash=path_hash(path);unsigned matches=0;
  uint32_t actual_size=0;unsigned long long actual_checksum=0;
  portENTER_CRITICAL(&g_raw_cache_mux);
  const pet_p4_raw_cache_t *cache=&g_caches[slot];
  if(cache->valid&&!g_cache_mutating[slot]&&!strcmp(cache->pack_id,pack)){
    for(unsigned i=0;i<cache->entry_count;i++){
      const pet_p4_raw_entry_t *entry=&cache->entries[i];
      if(entry->path_hash==hash){matches++;actual_size=entry->size;actual_checksum=entry->checksum;}
    }
  }
  bool ok=matches==1U&&actual_size==expected_size;
  if(ok){*size=actual_size;*checksum=actual_checksum;}
  portEXIT_CRITICAL(&g_raw_cache_mux);
  return ok;
}

bool pet_p4_raw_assets_locate(int slot,const char *logical_path,size_t expected_size,uint32_t *offset){
  if(!logical_path||!offset||!expected_size||!load_cache(slot))return false;
  unsigned long long hash=path_hash(logical_path);
  bool found=false;
  portENTER_CRITICAL(&g_raw_cache_mux);
  const pet_p4_raw_cache_t *cache=&g_caches[slot];
  for(unsigned i=0;cache->valid&&i<cache->entry_count;i++){
    const pet_p4_raw_entry_t *entry=&cache->entries[i];
    if(entry->path_hash==hash&&entry->size==expected_size){*offset=entry->offset;found=true;break;}
  }
  portEXIT_CRITICAL(&g_raw_cache_mux);
  return found;
}

bool pet_p4_raw_assets_read_range(int slot,uint32_t base,size_t total,size_t offset,unsigned char *out,size_t len){
  const uint64_t limit=source_size(slot);
  if(!limit||!out||!len||len>16384U||base<PET_P4_RAW_HEADER_BYTES
     ||offset>total||len>total-offset||base>limit||total>limit-base)return false;
  return source_read(slot,(uint32_t)((uint64_t)base+offset),out,len);
}

/* ---- TF source control -------------------------------------------------- */

bool pet_p4_raw_assets_tf_active(void) {
  return g_tf_active;
}

bool pet_p4_raw_assets_tf_pack_id(char *out, size_t out_size) {
  if (!g_tf_active || !out || out_size < sizeof(g_tf_pack)) return false;
  memcpy(out, g_tf_pack, sizeof(g_tf_pack));
  return true;
}

void pet_p4_raw_assets_close_tf(void) {
  if (!tf_lock()) return;
  if (g_tf) fclose(g_tf);
  g_tf = NULL;
  g_tf_size = 0;
  g_tf_active = false;
  memset(g_tf_pack, 0, sizeof(g_tf_pack));
  tf_unlock();
  portENTER_CRITICAL(&g_raw_cache_mux);
  invalidate_cache_locked(PET_P4_RAW_APPEARANCE_SLOT);
  portEXIT_CRITICAL(&g_raw_cache_mux);
}

/* Open <pack id first 8 hex>.RAW as slot 1. The 4 KiB header is re-verified
 * against the file system state, so a stale or truncated copy on the card is
 * rejected instead of being streamed as garbage. */
bool pet_p4_raw_assets_open_tf(const char *pack_id, char *error, size_t error_size) {
  if (!pet_p4_sd_mounted()) {
    set_error(error, error_size, "TF card is not mounted");
    return false;
  }
  if (!pack_id_is_valid(pack_id)) {
    set_error(error, error_size, "pack id is invalid");
    return false;
  }
  char name[16];
  char path[96];
  tf_path_for(pack_id, name, sizeof(name));
  snprintf(path, sizeof(path), "%s/%s", PET_P4_TF_APP_DIR, name);

  FILE *file = fopen(path, "rb");
  if (!file) {
    set_error(error, error_size, "appearance is not on the TF card");
    return false;
  }
  if (fseek(file, 0, SEEK_END) != 0) {
    fclose(file);
    set_error(error, error_size, "TF seek failed");
    return false;
  }
  long size = ftell(file);
  if (size < (long) PET_P4_RAW_HEADER_BYTES) {
    fclose(file);
    set_error(error, error_size, "TF image is too small");
    return false;
  }
  /* `asset/activate` runs on the protocol worker.  A 4 KiB automatic header
   * exhausts that worker's stack and resets the board while switching from an
   * internal appearance to a card-backed pack. */
  static EXT_RAM_BSS_ATTR unsigned char header[PET_P4_RAW_HEADER_BYTES];
  rewind(file);
  if (fread(header, 1, sizeof(header), file) != sizeof(header)
      || memcmp(header, PET_P4_RAW_MAGIC, sizeof(PET_P4_RAW_MAGIC)) != 0
      || get_u32(header + 8U) != PET_P4_RAW_HEADER_VERSION) {
    fclose(file);
    set_error(error, error_size, "TF image header is invalid");
    return false;
  }
  char header_pack[PET_P4_RAW_PACK_ID_BYTES + 1U];
  memcpy(header_pack, header + 24U, PET_P4_RAW_PACK_ID_BYTES);
  header_pack[PET_P4_RAW_PACK_ID_BYTES] = '\0';
  uint32_t data_end = get_u32(header + 16U);
  if (strcmp(header_pack, pack_id) != 0 || data_end < PET_P4_RAW_HEADER_BYTES
      || data_end > (uint32_t) size) {
    fclose(file);
    set_error(error, error_size, "TF image does not match the pack id");
    return false;
  }

  if (!tf_lock()) {
    fclose(file);
    set_error(error, error_size, "TF lock unavailable");
    return false;
  }
  if (g_tf) fclose(g_tf);
  g_tf = file;
  g_tf_size = (size_t) size;
  memcpy(g_tf_pack, header_pack, sizeof(g_tf_pack));
  g_tf_active = true;
  tf_unlock();

  portENTER_CRITICAL(&g_raw_cache_mux);
  invalidate_cache_locked(PET_P4_RAW_APPEARANCE_SLOT);
  portEXIT_CRITICAL(&g_raw_cache_mux);
  tf_record(true, NULL);
  return true;
}

/* TF writes require internal DMA-capable staging, never a PSRAM pointer.
 * Reserve it only during a transaction; fall back to smaller chunks safely. */
static unsigned char *tf_dma_buffer_alloc(size_t *bytes) {
  *bytes = PET_P4_TF_IO_CHUNK;
  unsigned char *p = NULL;
  while (*bytes >= 4096U && !p) {
    p = heap_caps_malloc(*bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!p) *bytes /= 2U;
  }
  return p;
}

/* Copy a flash slot image onto the card so it can later be played without any
 * desktop transfer. Used by control/appearance-tf copy and by PC M2 later. */
bool pet_p4_raw_assets_export_to_tf(int from_slot, const char *pack_id,
                                    char *error, size_t error_size) {
  if (!pet_p4_sd_mounted()) {
    set_error(error, error_size, "TF card is not mounted");
    tf_record(false, "TF card is not mounted");
    return false;
  }
  if (from_slot < 0 || from_slot >= PET_P4_RAW_SLOT_COUNT || !pack_id_is_valid(pack_id)) {
    set_error(error, error_size, "export source is invalid");
    tf_record(false, "export source is invalid");
    return false;
  }
  const esp_partition_t *partition = raw_partition_for_slot(from_slot);
  if (!partition) {
    set_error(error, error_size, "flash appearance slot is unavailable");
    tf_record(false, "flash appearance slot is unavailable");
    return false;
  }
  if (!load_cache(from_slot)) {
    set_error(error, error_size, "flash appearance slot is empty");
    tf_record(false, "flash appearance slot is empty");
    return false;
  }
  unsigned char header[PET_P4_RAW_HEADER_BYTES];
  if (esp_partition_read(partition, 0, header, sizeof(header)) != ESP_OK) {
    set_error(error, error_size, "flash header read failed");
    tf_record(false, "flash header read failed");
    return false;
  }
  char stored_pack[PET_P4_RAW_PACK_ID_BYTES + 1U];
  memcpy(stored_pack, header + 24U, PET_P4_RAW_PACK_ID_BYTES);
  stored_pack[PET_P4_RAW_PACK_ID_BYTES] = '\0';
  uint32_t data_end = get_u32(header + 16U);
  if (strcmp(stored_pack, pack_id) != 0 || data_end < PET_P4_RAW_HEADER_BYTES
      || data_end > (uint32_t) partition->size) {
    set_error(error, error_size, "flash slot does not hold this pack id");
    tf_record(false, "flash slot does not hold this pack id");
    return false;
  }

  mkdir(PET_P4_TF_DIR, 0777);
  mkdir(PET_P4_TF_APP_DIR, 0777);
  char name[16];
  char path[96];
  tf_path_for(pack_id, name, sizeof(name));
  snprintf(path, sizeof(path), "%s/%s", PET_P4_TF_APP_DIR, name);

  /* This DMA staging buffer is only needed during the copy. Allocate it
   * before opening the destination, and keep it in internal DMA-capable RAM. */
  size_t chunk_bytes;
  unsigned char *chunk = tf_dma_buffer_alloc(&chunk_bytes);
  if (!chunk) {
    set_error(error, error_size, "TF DMA buffer unavailable");
    tf_record(false, "TF DMA buffer unavailable");
    return false;
  }
  FILE *file = fopen(path, "wb");
  if (!file) {
    heap_caps_free(chunk);
    snprintf(error, error_size, "cannot create TF image errno=%d path=%s", errno, path);
    tf_record(false, "cannot create the TF image");
    return false;
  }
  uint32_t done = 0;
  bool ok = true;
  while (done < data_end) {
    size_t want = data_end - done;
    if (want > chunk_bytes) want = chunk_bytes;
    if (esp_partition_read(partition, done, chunk, want) != ESP_OK
        || fwrite(chunk, 1, want, file) != want) {
      ok = false;
      break;
    }
    done += (uint32_t) want;
    /* Same WiFi-SDIO starvation guard as the staged-write commit loop. */
    vTaskDelay(1);
  }
  if (fclose(file) != 0) ok = false;
  heap_caps_free(chunk);
  if (!ok) {
    unlink(path);
    set_error(error, error_size, "TF write failed");
    tf_record(false, "TF write failed");
    return false;
  }
  tf_record(true, NULL);
  return true;
}

/* Write a PC-built raw image straight to the card. The staging name is 8.3
 * (8 hex chars + .TMP) because this build has FATFS long filenames disabled. */
bool pet_p4_raw_assets_tf_write_begin(const char *pack_id, uint32_t bytes,
                                      char *error, size_t error_size) {
  char name[16];
  if (pet_p4_raw_assets_tf_write_active()) pet_p4_raw_assets_tf_write_abort();
  if (!pet_p4_sd_mounted()) {
    set_error(error, error_size, "TF card is not mounted");
    tf_record(false, "TF card is not mounted");
    return false;
  }
  if (!pack_id_is_valid(pack_id) || bytes <= PET_P4_RAW_HEADER_BYTES) {
    set_error(error, error_size, "TF write request is invalid");
    tf_record(false, "TF write request is invalid");
    return false;
  }
  if (bytes > PET_P4_TF_WRITE_MAX_BYTES) {
    set_error(error, error_size, "TF image exceeds the staged-write budget");
    tf_record(false, "TF image exceeds the staged-write budget");
    return false;
  }
  mkdir(PET_P4_TF_DIR, 0777);
  mkdir(PET_P4_TF_APP_DIR, 0777);
  tf_path_for(pack_id, name, sizeof(name));
  snprintf(g_tf_write_final, sizeof(g_tf_write_final), "%s/%s", PET_P4_TF_APP_DIR, name);
  /* Copy as a C string, not the whole fixed buffer: strlen() below must see
   * the path terminator, otherwise the .TMP rename writes past the name. */
  snprintf(g_tf_write_tmp, sizeof(g_tf_write_tmp), "%s", g_tf_write_final);
  /* .RAW is four bytes including the dot; replacing only three leaves a
   * double dot (01234567..TMP), which FATFS rejects with EINVAL. */
  memcpy(g_tf_write_tmp + strlen(g_tf_write_tmp) - 4U, ".TMP", 4U);
  /* Cache in PSRAM only: no card IO happens until commit. */
  g_tf_write_data = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!g_tf_write_data) {
    set_error(error, error_size, "TF staging buffer allocation failed");
    tf_record(false, "TF staging buffer allocation failed");
    return false;
  }
  memcpy(g_tf_write_pack, pack_id, PET_P4_RAW_PACK_ID_BYTES);
  g_tf_write_pack[PET_P4_RAW_PACK_ID_BYTES] = '\0';
  g_tf_write_total = bytes;
  g_tf_write_received = 0;
  g_tf_write_next_index = 0;
  g_tf_write_last_len = 0;
  g_tf_write_checksum = 0xcbf29ce484222325ULL;
  g_tf_write_manifest[0] = '\0';
  g_tf_write_active = true;
  tf_record(true, NULL);
  return true;
}

bool pet_p4_raw_assets_tf_write_chunk(uint32_t index, const unsigned char *data,
                                      size_t len, char *error, size_t error_size) {
  /* A lost chunk ack makes the sender resend the SAME chunk while the write
   * cursor has already advanced: accept it idempotently (same index+length),
   * matching the OTA channel's duplicate semantics. */
  if (g_tf_write_data && len && index + 1U == g_tf_write_next_index
      && len == g_tf_write_last_len) {
    tf_record(true, NULL);
    return true;
  }
  if (!g_tf_write_data || !data || !len || index != g_tf_write_next_index
      || (uint64_t) g_tf_write_received + len > (uint64_t) g_tf_write_total) {
    set_error(error, error_size, "TF write chunk is out of sequence");
    tf_record(false, "TF write chunk is out of sequence");
    return false;
  }
  memcpy(g_tf_write_data + g_tf_write_received, data, len);
  g_tf_write_checksum = fnv1a64_update(g_tf_write_checksum, data, len);
  g_tf_write_received += (uint32_t) len;
  g_tf_write_next_index += 1U;
  g_tf_write_last_len = (uint32_t) len;
  tf_record(true, NULL);
  return true;
}

bool pet_p4_raw_assets_tf_write_commit(uint32_t bytes,
                                       unsigned long long checksum,
                                       char *error, size_t error_size) {
  unsigned char *data = g_tf_write_data;
  if (!data || bytes != g_tf_write_total
      || g_tf_write_received != g_tf_write_total
      || (checksum && checksum != g_tf_write_checksum)) {
    pet_p4_raw_assets_tf_write_abort();
    set_error(error, error_size, "TF image checksum or size mismatch");
    return false;
  }
  /* Reserve DMA before closing the active image or changing staging ownership.
   * If memory is scarce the caller can retry or abort the intact transaction. */
  size_t block_bytes;
  unsigned char *block = tf_dma_buffer_alloc(&block_bytes);
  if (!block) {
    set_error(error, error_size, "TF DMA buffer unavailable");
    tf_record(false, "TF DMA buffer unavailable");
    return false;
  }
  /* Take ownership before the one sequential card write so a failure frees
   * the buffer exactly once; abort() no longer sees an active staging. */
  g_tf_write_data = NULL;
  g_tf_write_active = false;
  if (g_tf_active && strcmp(g_tf_pack, g_tf_write_pack) == 0) {
    pet_p4_raw_assets_close_tf();
  }
  FILE *file = fopen(g_tf_write_tmp, "wb");
  if (!file) {
    snprintf(error, error_size, "cannot create TF image errno=%d path=%s", errno, g_tf_write_tmp);
    tf_record(false, "cannot create the TF image");
    heap_caps_free(block);
    free(data);
    return false;
  }
  /* SDMMC DMA cannot source from PSRAM: stage every block through internal
   * RAM exactly like export_to_tf does. Writing the PSRAM pointer directly
   * crashes the board (white screen reboot) mid-commit. The same controller
   * also serves the C6 WiFi co-processor (slot 1): yield between blocks so
   * the WiFi SDIO RX path is not starved — without this the hosted driver's
   * double-buffer allocation asserts (sdio_rx_get_buffer) and reboots. */
  uint32_t done = 0;
  bool ok = true;
  while (done < bytes) {
    size_t want = bytes - done;
    if (want > block_bytes) want = block_bytes;
    memcpy(block, data + done, want);
    if (fwrite(block, 1, want, file) != want) {
      ok = false;
      break;
    }
    done += (uint32_t) want;
    vTaskDelay(1);
  }
  if (fclose(file) != 0) ok = false;
  heap_caps_free(block);
  free(data);
  if (!ok) {
    unlink(g_tf_write_tmp);
    set_error(error, error_size, "TF write failed");
    tf_record(false, "TF write failed");
    return false;
  }
  /* Re-saving a pack replaces the card copy: FATFS rename refuses an existing
   * target, so clear the old image (and its stale manifest copy) first. */
  {
    char old_manifest[96];
    if (pet_p4_raw_assets_tf_manifest_path(g_tf_write_pack, old_manifest, sizeof(old_manifest))) {
      unlink(old_manifest);
    }
    unlink(g_tf_write_final);
  }
  if (rename(g_tf_write_tmp, g_tf_write_final) != 0) {
    unlink(g_tf_write_tmp);
    set_error(error, error_size, "TF image publish failed");
    tf_record(false, "TF image publish failed");
    return false;
  }
  /* Publish the card-side manifest copy before clearing the staging state:
   * asset activation later needs it to register the SPIFFS manifest/marker. */
  bool manifest_saved = true;
  if (g_tf_write_manifest[0]) {
    manifest_saved = pet_p4_raw_assets_tf_manifest_write(g_tf_write_pack, g_tf_write_manifest);
  }
  g_tf_write_pack[0] = '\0';
  g_tf_write_total = 0;
  g_tf_write_received = 0;
  g_tf_write_next_index = 0;
  g_tf_write_last_len = 0;
  g_tf_write_manifest[0] = '\0';
  (void) manifest_saved;
  tf_record(true, NULL);
  return true;
}

void pet_p4_raw_assets_tf_write_manifest_store(const char *manifest) {
  if (!manifest || !manifest[0]) {
    g_tf_write_manifest[0] = '\0';
    return;
  }
  size_t len = strlen(manifest);
  if (len >= sizeof(g_tf_write_manifest)) {
    g_tf_write_manifest[0] = '\0';
    tf_record(false, "TF manifest too large for staging");
    return;
  }
  memcpy(g_tf_write_manifest, manifest, len + 1U);
}

void pet_p4_raw_assets_tf_write_abort(void) {
  if (!g_tf_write_active && !g_tf_write_data) return;
  /* No FILE* exists before commit; this only removes a possible stale temp
   * name. The active staged bytes are always the PSRAM allocation below. */
  g_tf_write_active = false;
  unlink(g_tf_write_tmp);
  if (g_tf_write_data) {
    free(g_tf_write_data);
    g_tf_write_data = NULL;
  }
  g_tf_write_manifest[0] = '\0';
  g_tf_write_pack[0] = '\0';
  g_tf_write_total = 0;
  g_tf_write_received = 0;
  g_tf_write_next_index = 0;
  g_tf_write_last_len = 0;
  tf_record(false, "TF write aborted");
}

bool pet_p4_raw_assets_tf_write_active(void) {
  return g_tf_write_active || g_tf_write_data != NULL;
}

bool pet_p4_raw_assets_tf_last_ok(void) {
  return s_tf_last_ok;
}

/* Enumerate the images actually present on the card, verifying each header so
 * a half-written or foreign file is not advertised as playable. */
int pet_p4_raw_assets_tf_list(char *out, size_t out_size) {
  if (!out || out_size < 8) return -1;
  out[0] = '\0';
  if (!pet_p4_sd_mounted()) return -1;
  DIR *dir = opendir(PET_P4_TF_APP_DIR);
  if (!dir) {
    snprintf(out, out_size, "{\"items\":[],\"error\":\"card directory missing\"}");
    return 0;
  }
  int count = 0;
  size_t used = 0;
  used += (size_t) snprintf(out + used, out_size - used, "{\"items\":[");
  struct dirent *entry;
  while ((entry = readdir(dir)) != NULL && count < 24) {
    const char *name = entry->d_name;
    size_t name_len = strlen(name);
    if (name_len < 4 || strcasecmp(name + name_len - 4, ".RAW") != 0) continue;
    char path[96];
    snprintf(path, sizeof(path), "%s/%s", PET_P4_TF_APP_DIR, name);
    FILE *file = fopen(path, "rb");
    if (!file) continue;
    static unsigned char header[PET_P4_RAW_HEADER_BYTES];  /* keep 4 KiB off the caller stack */
    if (fread(header, 1, sizeof(header), file) != sizeof(header)
        || memcmp(header, PET_P4_RAW_MAGIC, sizeof(PET_P4_RAW_MAGIC)) != 0) {
      fclose(file);
      continue;
    }
    fseek(file, 0, SEEK_END);
    long bytes = ftell(file);
    fclose(file);
    char pack[PET_P4_RAW_PACK_ID_BYTES + 1U];
    memcpy(pack, header + 24U, PET_P4_RAW_PACK_ID_BYTES);
    pack[PET_P4_RAW_PACK_ID_BYTES] = '\0';
    if (!pack_id_is_valid(pack)) continue;
    if (used + 140 >= out_size) break;
    /* A card image without its <pack8>.MAN manifest copy cannot be registered
     * for activation: the desktop must re-save it (which also writes the .MAN). */
    char manifest_path[96];
    bool has_manifest = pet_p4_raw_assets_tf_manifest_path(pack, manifest_path, sizeof(manifest_path))
      && access(manifest_path, F_OK) == 0;
    used += (size_t) snprintf(out + used, out_size - used, "%s{\"packId\":\"%s\",\"bytes\":%ld,\"hasManifest\":%s}",
                              count ? "," : "", pack, bytes, has_manifest ? "true" : "false");
    count += 1;
  }
  closedir(dir);
  snprintf(out + used, out_size - used, "],\"count\":%d}", count);
  return count;
}

const char *pet_p4_raw_assets_tf_last_error(void) {
  return s_tf_last_error;
}

bool pet_p4_raw_assets_tf_remove(const char *pack_id, char *error, size_t error_size) {
  if (!pet_p4_sd_mounted()) {
    set_error(error, error_size, "TF card is not mounted");
    tf_record(false, "TF card is not mounted");
    return false;
  }
  if (!pack_id_is_valid(pack_id)) {
    set_error(error, error_size, "pack id is invalid");
    tf_record(false, "pack id is invalid");
    return false;
  }
  char name[16];
  char path[96];
  tf_path_for(pack_id, name, sizeof(name));
  snprintf(path, sizeof(path), "%s/%s", PET_P4_TF_APP_DIR, name);
  char active[PET_P4_RAW_PACK_ID_BYTES + 1U] = {0};
  if (pet_p4_raw_assets_tf_pack_id(active, sizeof(active)) && strcmp(active, pack_id) == 0) {
    pet_p4_raw_assets_close_tf();
  }
  if (unlink(path) != 0) {
    set_error(error, error_size, "TF image not removed");
    tf_record(false, "TF image not removed");
    return false;
  }
  tf_record(true, NULL);
  return true;
}
