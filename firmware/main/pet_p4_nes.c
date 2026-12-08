/* Hachimo P4 NES page: TF ROM picker, InfoNES core, dual-core frame
 * handoff, game audio and a reversible background-work pause. */

#include "pet_p4_nes.h"
#include "pet_p4_nes_color.h"
#include "pet_p4_nes_frame.h"
#include "pet_p4_nes_controls.h"
#include "pet_p4_audio.h"
#include "pet_p4_audio_nes_rebuffer.h"
#include "pet_p4_sd.h"
/* ---- InfoNES core (component: infones) --------------------------------
 * Flat C entry points; WorkFrame is RGB555 plus a priority marker. The
 * published snapshots convert it to the panel's RGB565 format. */
bool pet_infones_init(void);
int  pet_infones_load(const char *pszPath);
int  pet_infones_failed_mapper(void);
void pet_infones_cycle(void);
void pet_infones_release(void);
void pet_infones_deinit(void);
const unsigned short *pet_infones_frame(void);
const void *pet_infones_pattern_buffer(void);
void pet_infones_set_pad(unsigned int mask);
void pet_infones_set_audio_sink(void (*sink)(short));

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *TAG = "pet_nes";

/* Filled by the vendored core when built with XNES_PROFILE. */

/* Filled by the vendored core when built with XNES_PROFILE. */

#define PET_NES_ROM_DIR   "/sdcard/hachimo/NES"
#define PET_NES_MAX_ROMS  64
#define PET_NES_ROM_MAX   (1024u * 1024u)   /* 1 MiB covers virtually all iNES carts */

/* Largest ROM payload is <1 MiB; scan table is small. Both live in PSRAM via
 * static pointers allocated lazily, never as internal-RAM statics. */
typedef struct {
    pet_nes_rom_entry_t *entries;
    unsigned count;
} nes_rom_list_t;

static bool s_core_ready;
static nes_rom_list_t *s_roms;              /* PSRAM */
static atomic_uint s_buttons;                /* physical player-1 held state */
static uint8_t s_pulse_left[8];             /* frames remaining per bit index */
static atomic_bool s_exit_pending;
static atomic_bool s_active;
static uint32_t s_frame_index;
static char s_loaded_name[96];
static char s_last_error[96];

/* UI mode: ROM picker vs. running game. */
typedef enum { NES_MODE_IDLE = 0, NES_MODE_PICKER, NES_MODE_PLAY } nes_mode_t;
static _Atomic(nes_mode_t) s_mode;
static unsigned s_picker_cursor;
#define NES_PICKER_PAGE_SIZE PET_NES_PICKER_PAGE_SIZE   /* one column, 6 spacious cards per page */

/* ---------------------- lock-free frame handoff --------------------------
 * The renderer must never hold the emulator lock: a 640x480 blit plus panel
 * rotation takes tens of ms, and the 60 Hz stepping task would be blocked for
 * that whole time (that was the reason games crawled even after the stepper
 * moved into its own task). Instead the stepper converts the finished NES
 * frame into an RGB565 snapshot and publishes it through a triple buffer; the
 * renderer only reads the newest published snapshot and never touches ctx. */
#define NES_SNAP_W   256
#define NES_SNAP_H   240
#define NES_SNAP_PIX (NES_SNAP_W * NES_SNAP_H)
#define NES_SNAP_BUFS 3

static uint16_t *s_snap[NES_SNAP_BUFS];   /* PSRAM: 120 KiB each */
static portMUX_TYPE s_snap_mux = portMUX_INITIALIZER_UNLOCKED;
static int s_snap_reading = -1;
static volatile int s_snap_latest = -1;   /* index of newest ready snapshot */
static bool s_wifi_stopped_by_nes;
static bool s_wifi_was_connected;
static bool s_need_clear = true;          /* full-screen clear pending */

/* Performance counters, printed every 2 s while playing. */
static uint32_t s_perf_frames;        /* emulated frames in this window */
static uint64_t s_perf_step_us;       /* sum of core frame time */
static uint32_t s_perf_step_max_us;
static uint32_t s_perf_conv_us;       /* sum of snapshot conversion time */
static uint64_t s_perf_window_us;
static volatile uint32_t s_perf_draw_us;      /* last full draw cost */
static volatile uint32_t s_perf_draw_count;

/* The emulator must be stepped at a steady 60 Hz independent of the main
 * loop, whose H.264/pet rendering can block for hundreds of ms. Driving
 * xnes_step_frame() from the main loop makes games run at a few fps and the
 * APU starve. A dedicated task owns frame stepping and audio drain. */
static TaskHandle_t s_emu_task;
static void nes_emulation_task(void *arg);

/* Serialise ROM list refresh against ROM open. The main loop is the only
 * caller today, but the mutex keeps this safe if a scan is triggered from a
 * protocol task later. */
static SemaphoreHandle_t s_lock;

/* Our input mask is MSB-first (A=bit7 .. Right=bit0); InfoNES shifts its pad
 * latch out LSB-first (A=bit0 .. Right=bit7), so the byte must be mirrored. */
static uint8_t nes_pad_bits(uint8_t m)
{
    uint8_t r = 0;
    for (int i = 0; i < 8; i++)
        if (m & (1u << i)) r |= (uint8_t)(1u << (7 - i));
    return r;
}

static inline uint16_t rgb888_to_rgb565(uint32_t c)
{
    uint16_t r = (uint16_t)((c >> 16) & 0xF8u);
    uint16_t g = (uint16_t)((c >> 8) & 0xFCu);
    uint16_t b = (uint16_t)((c >> 0) & 0xF8u);
    return (uint16_t)((r << 8) | (g << 3) | (b >> 3));
}

/* ------------------------------ tiny bitmap font (5x7 ASCII) ------------- */
/* ROM names are 8.3 short names (A-Z, 0-9, '.', '_', '-'), so a compact glyph
 * table is enough for the picker and keeps this module self-contained. */
static const uint8_t nes_font[][5] = {
  {0x7E,0x11,0x11,0x11,0x7E}, /* A */
  {0x7F,0x49,0x49,0x49,0x36}, /* B */
  {0x3E,0x41,0x41,0x41,0x22}, /* C */
  {0x7F,0x41,0x41,0x22,0x1C}, /* D */
  {0x7F,0x49,0x49,0x49,0x41}, /* E */
  {0x7F,0x09,0x09,0x09,0x01}, /* F */
  {0x3E,0x41,0x49,0x49,0x7A}, /* G */
  {0x7F,0x08,0x08,0x08,0x7F}, /* H */
  {0x00,0x41,0x7F,0x41,0x00}, /* I */
  {0x20,0x40,0x41,0x3F,0x01}, /* J */
  {0x7F,0x08,0x14,0x22,0x41}, /* K */
  {0x7F,0x40,0x40,0x40,0x40}, /* L */
  {0x7F,0x02,0x0C,0x02,0x7F}, /* M */
  {0x7F,0x04,0x08,0x10,0x7F}, /* N */
  {0x3E,0x41,0x41,0x41,0x3E}, /* O */
  {0x7F,0x09,0x09,0x09,0x06}, /* P */
  {0x3E,0x41,0x51,0x21,0x5E}, /* Q */
  {0x7F,0x09,0x19,0x29,0x46}, /* R */
  {0x46,0x49,0x49,0x49,0x31}, /* S */
  {0x01,0x01,0x7F,0x01,0x01}, /* T */
  {0x3F,0x40,0x40,0x40,0x3F}, /* U */
  {0x1F,0x20,0x40,0x20,0x1F}, /* V */
  {0x7F,0x20,0x18,0x20,0x7F}, /* W */
  {0x63,0x14,0x08,0x14,0x63}, /* X */
  {0x07,0x08,0x70,0x08,0x07}, /* Y */
  {0x61,0x51,0x49,0x45,0x43}, /* Z */
  {0x3E,0x51,0x49,0x45,0x3E}, /* 0 */
  {0x00,0x42,0x7F,0x40,0x00}, /* 1 */
  {0x42,0x61,0x51,0x49,0x46}, /* 2 */
  {0x21,0x41,0x45,0x4B,0x31}, /* 3 */
  {0x18,0x14,0x12,0x7F,0x10}, /* 4 */
  {0x27,0x45,0x45,0x45,0x39}, /* 5 */
  {0x3C,0x4A,0x49,0x49,0x30}, /* 6 */
  {0x01,0x71,0x09,0x05,0x03}, /* 7 */
  {0x36,0x49,0x49,0x49,0x36}, /* 8 */
  {0x06,0x49,0x49,0x29,0x1E}, /* 9 */
  {0x00,0x60,0x60,0x00,0x00}, /* . */
  {0x40,0x40,0x40,0x40,0x40}, /* _ */
  {0x08,0x08,0x08,0x08,0x08}, /* - */
  {0x20,0x10,0x08,0x04,0x02}, /* / */
  {0x00,0x14,0x00,0x00,0x00}, /* : */
};
/* Alphabet, digits, and the three punctuation glyphs are stored compactly. */

static void nes_fill_rect(uint16_t *fb, int w, int h, int x, int y, int rw, int rh, uint16_t c)
{
    for (int yy = y; yy < y + rh && yy < h; yy++) {
        if (yy < 0) continue;
        uint16_t *row = fb + (size_t)yy * w;
        for (int xx = x; xx < x + rw && xx < w; xx++) {
            if (xx >= 0) row[xx] = c;
        }
    }
}

static void nes_draw_char(uint16_t *fb, int w, int h, int x, int y, char ch, uint16_t c, int scale)
{
    unsigned char k = (unsigned char)ch;
    if (ch >= 'a' && ch <= 'z') k = (unsigned char)(ch - 'a' + 'A');
    unsigned glyph;
    if (k >= 'A' && k <= 'Z') glyph = k - 'A';
    else if (k >= '0' && k <= '9') glyph = 26u + k - '0';
    else if (k == '.') glyph = 36;
    else if (k == '_') glyph = 37;
    else if (k == '-') glyph = 38;
    else if (k == '/') glyph = 39;
    else if (k == ':') glyph = 40;
    else return;
    const uint8_t *g = nes_font[glyph];
    for (int col = 0; col < 5; col++) {
        for (int row = 0; row < 7; row++) {
            if (g[col] & (1u << row)) {
                nes_fill_rect(fb, w, h, x + col * scale, y + row * scale, scale, scale, c);
            }
        }
    }
}

static void nes_draw_text(uint16_t *fb, int w, int h, int x, int y, const char *s, uint16_t c, int scale)
{
    int cx = x;
    for (const char *p = s; *p; p++) {
        nes_draw_char(fb, w, h, cx, y, *p, c, scale);
        cx += 6 * scale;
    }
}

/* ------------------------------ audio ring ------------------------------- */
/* InfoNES emits mono samples at 16 kHz into a bounded ring. The emulation
 * task sends one frame of audio to the shared I2S stream when available. */
#define NES_AUDIO_RING_FRAMES  (PET_P4_AUDIO_SAMPLE_RATE / 10)  /* 100 ms */
static int16_t *s_audio_ring;    /* PSRAM */
static volatile unsigned s_audio_wr;
static unsigned s_audio_rd;
static volatile bool s_audio_session_open;

static void nes_audio_alloc(void)
{
    if (s_audio_ring) return;
    s_audio_ring = (int16_t *)heap_caps_malloc(
        NES_AUDIO_RING_FRAMES * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_audio_ring) {
        s_audio_ring = (int16_t *)heap_caps_malloc(
            NES_AUDIO_RING_FRAMES * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
}

static void nes_audio_reset(void)
{
    nes_audio_alloc();
    s_audio_wr = 0;
    s_audio_rd = 0;
    if (s_audio_ring) memset(s_audio_ring, 0, NES_AUDIO_RING_FRAMES * sizeof(int16_t));
}

static void nes_audio_sink(short sample)
{
    if (!s_audio_ring) return;
    unsigned wr = s_audio_wr;
    unsigned next = (wr + 1) % NES_AUDIO_RING_FRAMES;
    if (next != s_audio_rd) {
        s_audio_ring[wr] = (int16_t)sample;
        s_audio_wr = next;
    }
}

static void ensure_lock(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
}

static void lock_take(void)
{
    ensure_lock();
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void lock_give(void)
{
    if (s_lock) xSemaphoreGive(s_lock);
}

/* ------------------------------ ROM discovery ---------------------------- */

static bool is_nes_ext(const char *name)
{
    size_t n = strlen(name);
    if (n < 5) return false;
    return strcasecmp(name + n - 4, ".NES") == 0;
}

static int compare_rom_entry(const void *a, const void *b)
{
    const pet_nes_rom_entry_t *ea = (const pet_nes_rom_entry_t *)a;
    const pet_nes_rom_entry_t *eb = (const pet_nes_rom_entry_t *)b;
    return strcasecmp(ea->name, eb->name);
}

unsigned pet_p4_nes_scan_roms(void)
{
    if (!pet_p4_sd_mounted() && !pet_p4_sd_retry()) {
        snprintf(s_last_error, sizeof(s_last_error), "TF card unavailable");
        return 0;
    }
    lock_take();

    if (s_roms) {
        if (s_roms->entries) heap_caps_free(s_roms->entries);
        heap_caps_free(s_roms);
        s_roms = NULL;
    }
    s_roms = (nes_rom_list_t *)heap_caps_malloc(sizeof(nes_rom_list_t),
                                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_roms) {
        s_roms = (nes_rom_list_t *)heap_caps_malloc(sizeof(nes_rom_list_t),
                                                    MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (!s_roms) { lock_give(); return 0; }
    s_roms->entries = NULL;
    s_roms->count = 0;

    DIR *dir = opendir(PET_NES_ROM_DIR);
    if (!dir) {
        snprintf(s_last_error, sizeof(s_last_error), "cannot open %s", PET_NES_ROM_DIR);
        ESP_LOGW(TAG, "%s", s_last_error);
        lock_give();
        return 0;
    }

    pet_nes_rom_entry_t *table = (pet_nes_rom_entry_t *)heap_caps_malloc(
        sizeof(pet_nes_rom_entry_t) * PET_NES_MAX_ROMS, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!table) {
        snprintf(s_last_error, sizeof(s_last_error), "ROM table alloc failed");
        closedir(dir);
        lock_give();
        return 0;
    }

    struct dirent *ent;
    unsigned count = 0;
    unsigned skipped = 0;
    while ((ent = readdir(dir)) != NULL && count < PET_NES_MAX_ROMS) {
        if (!is_nes_ext(ent->d_name)) continue;
        char full[288];
        int path_len = snprintf(full, sizeof(full), "%s/%s", PET_NES_ROM_DIR, ent->d_name);
        if (path_len < 0 || (size_t)path_len >= sizeof(full)) { skipped++; continue; }
        struct stat st;
        if (stat(full, &st) != 0 || st.st_size < 16 || st.st_size > PET_NES_ROM_MAX) {
            skipped++;
            continue;
        }
        snprintf(table[count].name, sizeof(table[count].name), "%s", ent->d_name);
        snprintf(table[count].path, sizeof(table[count].path), "%s", full);
        table[count].bytes = (uint32_t)st.st_size;
        ESP_LOGI(TAG, "ROM[%u] %s (%u bytes)", count, table[count].name, (unsigned)table[count].bytes);
        count++;
    }
    closedir(dir);

    if (count > 1) {
        qsort(table, count, sizeof(pet_nes_rom_entry_t), compare_rom_entry);
    }

    s_roms->entries = table;
    s_roms->count = count;
    if (count == 0) {
        snprintf(s_last_error, sizeof(s_last_error),
                 "0 ROMs in %s (skipped=%u)", PET_NES_ROM_DIR, skipped);
    } else {
        s_last_error[0] = '\0';
    }
    ESP_LOGI(TAG, "ROMs %u skipped %u", count, skipped);
    lock_give();
    return count;
}

const pet_nes_rom_entry_t *pet_p4_nes_rom_at(unsigned index)
{
    if (!s_roms || index >= s_roms->count) return NULL;
    return &s_roms->entries[index];
}

unsigned pet_p4_nes_rom_count(void)
{
    return s_roms ? s_roms->count : 0;
}

/* ------------------------------ ROM picker ------------------------------- */

bool pet_p4_nes_enter(void)
{
    /* scan_roms() takes s_lock internally. s_lock is a NON-recursive mutex,
     * so it must NOT be held here while calling it - that deadlocks the main
     * task and freezes the whole pet UI. Scan first, then lock for state. */
    unsigned count = pet_p4_nes_scan_roms();
    lock_take();
    if (count == 0) {
        s_mode = NES_MODE_IDLE;
        s_active = false;
        lock_give();
        return false;
    }
    /* Keep any previous game loaded, but show the picker first. */
    s_mode = NES_MODE_PICKER;
    s_picker_cursor = 0;
    s_exit_pending = false;
    s_active = true;
    lock_give();
    return true;
}

bool pet_p4_nes_picker_active(void) { return s_mode == NES_MODE_PICKER; }
unsigned pet_p4_nes_picker_cursor(void) { return s_picker_cursor; }

void pet_p4_nes_picker_move(int dx, int dy)
{
    if (s_mode != NES_MODE_PICKER) return;
    unsigned count = pet_p4_nes_rom_count();
    if (count == 0) return;
    /* Single-column list: up/down move one game (wrapping); left/right turn a page. */
    unsigned cur = s_picker_cursor < count ? s_picker_cursor : 0;
    if (dy < 0) {
        cur = (cur == 0) ? (count - 1) : (cur - 1);
    } else if (dy > 0) {
        cur = (cur + 1 >= count) ? 0 : (cur + 1);
    } else if (dx < 0) {
        unsigned pages = (count + NES_PICKER_PAGE_SIZE - 1) / NES_PICKER_PAGE_SIZE;
        unsigned page = cur / NES_PICKER_PAGE_SIZE;
        page = (page == 0) ? (pages - 1) : (page - 1);
        cur = page * NES_PICKER_PAGE_SIZE;
    } else if (dx > 0) {
        unsigned pages = (count + NES_PICKER_PAGE_SIZE - 1) / NES_PICKER_PAGE_SIZE;
        unsigned page = (cur / NES_PICKER_PAGE_SIZE + 1) % pages;
        cur = page * NES_PICKER_PAGE_SIZE;
    }
    if (cur >= count) cur = count - 1;
    s_picker_cursor = cur;
    s_last_error[0] = '\0';
}

bool pet_p4_nes_picker_select(unsigned index)
{
    if (s_mode != NES_MODE_PICKER) return false;
    unsigned count = pet_p4_nes_rom_count();
    if (index >= count) return false;
    s_picker_cursor = index;
    s_last_error[0] = '\0';
    return true;
}

int pet_p4_nes_picker_hit(int x, int y)
{
    if (s_mode != NES_MODE_PICKER) return -1;
    unsigned count = pet_p4_nes_rom_count();
    if (count == 0) return -1;
    if (x < PET_NES_PICKER_LIST_X || x >= PET_NES_PICKER_LIST_X + PET_NES_PICKER_CARD_W) {
        return -1;
    }
    unsigned cur = s_picker_cursor < count ? s_picker_cursor : 0;
    unsigned first = (cur / NES_PICKER_PAGE_SIZE) * NES_PICKER_PAGE_SIZE;
    for (unsigned r = 0; r < NES_PICKER_PAGE_SIZE; r++) {
        unsigned idx = first + r;
        if (idx >= count) break;
        int top = PET_NES_PICKER_LIST_Y + (int)r * PET_NES_PICKER_CARD_STEP_Y;
        if (y >= top && y < top + PET_NES_PICKER_CARD_H) {
            return (int)idx;
        }
    }
    return -1;
}

bool pet_p4_nes_picker_confirm(void)
{
    if (s_mode != NES_MODE_PICKER) return false;
    return pet_p4_nes_open(s_picker_cursor);
}

void pet_p4_nes_back_to_picker(void)
{
    lock_take();
    s_mode = NES_MODE_PICKER;
    s_active = true;
    s_exit_pending = false;
    if (s_audio_session_open) {
        pet_p4_audio_stream_flush();
        s_audio_session_open = false;
    }
    lock_give();
}

/* ------------------------------ ROM loading ------------------------------ */

bool pet_p4_nes_open(unsigned index)
{
    lock_take();
    s_last_error[0] = '\0';
    const pet_nes_rom_entry_t *rom = pet_p4_nes_rom_at(index);
    if (!rom) {
        snprintf(s_last_error, sizeof(s_last_error), "no ROM at index %u (count=%u)",
                 index, pet_p4_nes_rom_count());
        lock_give();
        return false;
    }

    /* Snapshot ring lives in PSRAM and is reused across games. InfoNES renders
     * 256x240 RGB565 into WorkFrame, i.e. the format the UI blitter reads. */
    if (!s_snap[0]) {
        for (int i = 0; i < NES_SNAP_BUFS; i++) {
            s_snap[i] = (uint16_t *)heap_caps_malloc(NES_SNAP_PIX * sizeof(uint16_t),
                                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!s_snap[i]) break;
        }
        if (!s_snap[NES_SNAP_BUFS - 1]) {
            for (int i = 0; i < NES_SNAP_BUFS; ++i) {
                if (s_snap[i]) heap_caps_free(s_snap[i]);
                s_snap[i] = NULL;
            }
            snprintf(s_last_error, sizeof(s_last_error), "no frame buffers");
            lock_give();
            return false;
        }
        for (int i = 0; i < NES_SNAP_BUFS; i++)
            memset(s_snap[i], 0, NES_SNAP_PIX * sizeof(uint16_t));
    }

    portENTER_CRITICAL(&s_snap_mux);
    s_snap_latest = 0;
    portEXIT_CRITICAL(&s_snap_mux);
    s_need_clear = true;
    s_perf_frames = 0;
    s_perf_step_us = 0;
    s_perf_step_max_us = 0;
    s_perf_conv_us = 0;
    s_perf_window_us = (uint64_t)esp_timer_get_time();
    s_perf_draw_us = 0;
    s_perf_draw_count = 0;

    /* Initialise the core once, then load the cartridge. InfoNES parses the
     * iNES header and installs the mapper inside InfoNES_Load(). */
    if (!s_core_ready) {
        if (!pet_infones_init()) {
            snprintf(s_last_error, sizeof(s_last_error), "NES memory unavailable");
            lock_give();
            return false;
        }
        s_core_ready = true;
    }
    /* Stop the old core before InfoNES_Load releases its ROM banks. */
    s_mode = NES_MODE_PICKER;
    s_loaded_name[0] = '\0';
    if (s_audio_session_open) {
        pet_p4_audio_stream_flush();
        s_audio_session_open = false;
    }
    nes_audio_reset();
    pet_infones_set_audio_sink(nes_audio_sink);
    if (pet_infones_load(rom->path) != 0) {
        int mapper = pet_infones_failed_mapper();
        if (mapper >= 0)
            snprintf(s_last_error, sizeof(s_last_error), "MAPPER %d UNSUPPORTED", mapper);
        else
            snprintf(s_last_error, sizeof(s_last_error), "ROM LOAD FAILED: %s", rom->name);
        ESP_LOGE(TAG, "%s", s_last_error);
        pet_infones_release();
        lock_give();
        return false;
    }
    /* Main UI and I2S workers are pinned to CPU0. Keep the emulator on the
     * other core, without suspending any task while it might own a lock. */
    if (!s_emu_task && xTaskCreatePinnedToCore(nes_emulation_task, "nes-emu", 8192,
            NULL, tskIDLE_PRIORITY + 5, &s_emu_task, 1) != pdPASS) {
        snprintf(s_last_error, sizeof(s_last_error), "NES task unavailable");
        pet_infones_release();
        lock_give();
        return false;
    }

    s_buttons = 0;
    memset(s_pulse_left, 0, sizeof(s_pulse_left));
    s_frame_index = 0;
    s_exit_pending = false;
    snprintf(s_loaded_name, sizeof(s_loaded_name), "%s", rom->name);
    s_mode = NES_MODE_PLAY;
    s_active = true;
    xTaskNotifyGive(s_emu_task);

    /* Game mode temporarily parks the radio when it was running. */
    if (!s_wifi_stopped_by_nes) {
        wifi_ap_record_t previous_ap;
        s_wifi_was_connected = esp_wifi_sta_get_ap_info(&previous_ap) == ESP_OK;
        s_wifi_stopped_by_nes = esp_wifi_stop() == ESP_OK;
    }

    ESP_LOGI(TAG, "CHR buffer in %s", esp_ptr_internal(pet_infones_pattern_buffer()) ? "internal RAM" : "PSRAM");
    ESP_LOGI(TAG, "game %s ram=%uK/%uK",
             s_loaded_name,
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) / 1024));
    lock_give();

    return true;
}

/* ------------------------------ runtime --------------------------------- */

bool pet_p4_nes_active(void) { return s_active; }
const char *pet_p4_nes_loaded_name(void) { return s_active ? s_loaded_name : ""; }

/* Step one emulated frame. Called only by the dedicated 60 Hz task. */
static void __attribute__((optimize("O2"))) nes_step_frame(void)
{
    if (!s_active || s_mode != NES_MODE_PLAY) return;

    /* Advance pulse countdowns and merge into the effective button mask. */
    uint8_t effective = s_buttons;
    for (unsigned i = 0; i < 8; i++) {
        if (s_pulse_left[i] == 0) continue;
        effective |= (uint8_t)(1u << i);
        --s_pulse_left[i];
    }

    pet_infones_set_pad(nes_pad_bits(effective));

    int64_t t0 = esp_timer_get_time();
    pet_infones_cycle();
    int64_t t1 = esp_timer_get_time();
    s_frame_index++;

    uint32_t step_us = (uint32_t)(t1 - t0);
    s_perf_step_us += step_us;
    if (step_us > s_perf_step_max_us) s_perf_step_max_us = step_us;
    s_perf_frames++;

    if (s_snap[0]) {
        portENTER_CRITICAL(&s_snap_mux);
        int wr = pet_nes_frame_next(s_snap_latest, s_snap_reading);
        portEXIT_CRITICAL(&s_snap_mux);
        const uint16_t *frame = pet_infones_frame();
        for (size_t i = 0; i < NES_SNAP_PIX; ++i)
            s_snap[wr][i] = pet_nes_rgb555_to_rgb565(frame[i]);
        int64_t t2 = esp_timer_get_time();
        uint32_t conv_us = (uint32_t)(t2 - t1);
        s_perf_conv_us += conv_us;
        portENTER_CRITICAL(&s_snap_mux);
        s_snap_latest = wr;
        portEXIT_CRITICAL(&s_snap_mux);
    }

    /* Never wait on codec I/O in the emulation task. Drain pending samples
     * in bounded chunks and preserve ownership of other audio sessions. */
    unsigned avail = (s_audio_wr + NES_AUDIO_RING_FRAMES - s_audio_rd) % NES_AUDIO_RING_FRAMES;
    if (!avail) return;
    if (!s_audio_session_open) {
        if (pet_p4_audio_stream_begin("nes-page") != ESP_OK) {
            s_audio_rd = s_audio_wr;
            return;
        }
        s_audio_session_open = true;
    }
    if (!pet_p4_audio_stream_nes_owned()) {
        s_audio_rd = s_audio_wr;
        return;
    }
    static int16_t chunk[PET_P4_AUDIO_SAMPLE_RATE / 50];
    unsigned need = (unsigned)pet_nes_audio_drain_count(avail, sizeof(chunk) / sizeof(chunk[0]));
    unsigned next_rd = s_audio_rd;
    for (unsigned i = 0; i < need; i++) {
        chunk[i] = s_audio_ring[next_rd];
        next_rd = (next_rd + 1) % NES_AUDIO_RING_FRAMES;
    }
    if (pet_p4_audio_stream_push_nes((const uint8_t *)chunk, need * sizeof(int16_t)) == ESP_OK)
        s_audio_rd = next_rd;
}

/* Emit a compact performance line every 2 s. This is the only honest way to
 * tell whether a slow game is limited by emulation, snapshot conversion or the
 * UI blit; guessing at it already cost one wasted firmware round. */
static void nes_perf_log(void)
{
    int64_t now = esp_timer_get_time();
    if (!s_perf_window_us) { s_perf_window_us = (uint64_t)now; return; }
    uint64_t elapsed = (uint64_t)(now - (int64_t)s_perf_window_us);
    if (elapsed < 2000000ULL) return;
    uint32_t n = s_perf_frames;
    if (n) {
        ESP_LOGI(TAG,
                 "perf %.1f fps | step %.2f max %.2f ms | copy %.2f | draw %.1f ms (%u)",
                 (double)n * 1000000.0 / (double)elapsed,
                 (double)s_perf_step_us / (double)n / 1000.0,
                 (double)s_perf_step_max_us / 1000.0,
                 (double)s_perf_conv_us / (double)n / 1000.0,
                 s_perf_draw_count ? (double)s_perf_draw_us / (double)s_perf_draw_count / 1000.0 : 0.0,
                 s_perf_draw_count);
    } else {
        ESP_LOGW(TAG, "stalled %u ms",
                 (unsigned)(elapsed / 1000ULL));
    }
    s_perf_frames = 0;
    s_perf_step_us = 0;
    s_perf_step_max_us = 0;
    s_perf_conv_us = 0;
    s_perf_draw_us = 0;
    s_perf_draw_count = 0;
    s_perf_window_us = (uint64_t)now;
}

/* Dedicated 60 Hz emulation task. The main loop's pet render can block for
 * hundreds of ms; stepping frames there starves the emulator and APU. This
 * task advances frames on an absolute deadline so there is no drift, and it
 * holds s_lock only for the duration of one step (never across rendering). */
static void nes_emulation_task(void *arg)
{
    (void)arg;
    const int64_t frame_us = 16667;   /* NTSC 59.94 Hz */
    int64_t next_us = 0;
    while (1) {
        int64_t now = esp_timer_get_time();
        if (s_mode != NES_MODE_PLAY) {
            next_us = 0;
            (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }
        if (!next_us || next_us < now - frame_us) next_us = now;
        if (now >= next_us) {
            lock_take();
            nes_step_frame();
            lock_give();
            next_us += frame_us;
            /* Only resync when we fell behind by a *whole* frame (load spike).
             * The previous check compared against the post-step time, which
             * fires whenever a frame takes ~16.6 ms - exactly our case - and
             * silently halved the frame rate by parking a full period. */
            int64_t after = esp_timer_get_time();
            if (after - next_us > frame_us)
                next_us = after;
            nes_perf_log();
        }
        int64_t wait = next_us - esp_timer_get_time();
        if (wait >= 1000) {
            vTaskDelay((TickType_t)((wait + 999) / 1000));
        }
    }
}

/* Main-loop hook kept for API compatibility: emulation now runs in its own
 * task, so this is intentionally a no-op. */
void pet_p4_nes_tick(void)
{
}

static bool nes_draw_frame(uint16_t *fb, int fb_width, int fb_height)
{
    /* Play mode: blit the newest published snapshot. No emulator lock is taken
     * here on purpose - a 640x480 scale + panel rotation costs tens of ms and
     * must never stall the 60 Hz stepper. */
    portENTER_CRITICAL(&s_snap_mux);
    int rd = s_snap_latest;
    s_snap_reading = rd;
    portEXIT_CRITICAL(&s_snap_mux);
    if (!s_snap[0] || rd < 0) {
        portENTER_CRITICAL(&s_snap_mux);
        s_snap_reading = -1;
        portEXIT_CRITICAL(&s_snap_mux);
        return false;
    }

    int64_t draw_t0 = esp_timer_get_time();

    /* 256x240 -> 2x = 512x480, centred horizontally in the 640x480 buffer. */
    const int src_w = 256, src_h = 240;
    int scale = 2;
    int draw_w = src_w * scale;      /* 512 */
    int draw_h = src_h * scale;      /* 480 */
    if (draw_w > fb_width || draw_h > fb_height) {
        scale = 1;
        draw_w = src_w;
        draw_h = src_h;
    }
    int ox = (fb_width - draw_w) / 2;
    int oy = (fb_height - draw_h) / 2;
    if (ox < 0) ox = 0;
    if (oy < 0) oy = 0;

    /* Clear the letterbox bars only when the page is (re)entered; the game
     * area itself is rewritten every frame, so a per-frame full clear of
     * 614 KiB was pure waste. */
    if (s_need_clear) {
        for (int y = 0; y < fb_height; y++) {
            uint16_t *row = fb + (size_t)y * fb_width;
            for (int x = 0; x < fb_width; x++) row[x] = 0x0000u;
        }
        s_need_clear = false;
    }

    const uint16_t *src = s_snap[rd];
    for (int y = 0; y < src_h; y++) {
        const uint16_t *s = src + (size_t)y * src_w;
        uint16_t *dst0 = fb + (size_t)(oy + y * scale) * fb_width + ox;
        uint16_t *dst1 = (scale == 2 && oy + y * 2 + 1 < fb_height) ? dst0 + fb_width : NULL;
        if (scale == 1) {
            for (int x = 0; x < src_w; x++) dst0[x] = s[x];
        } else {
            for (int x = 0; x < src_w; x++) {
                uint16_t c = s[x];
                dst0[x * 2] = c;
                dst0[x * 2 + 1] = c;
                if (dst1) { dst1[x * 2] = c; dst1[x * 2 + 1] = c; }
            }
        }
    }

    portENTER_CRITICAL(&s_snap_mux);
    s_snap_reading = -1;
    portEXIT_CRITICAL(&s_snap_mux);
    uint32_t draw_us = (uint32_t)(esp_timer_get_time() - draw_t0);
    s_perf_draw_us += draw_us;
    s_perf_draw_count++;
    return true;
}

bool pet_p4_nes_draw(uint16_t *fb, int fb_width, int fb_height)
{
    if (!s_active || !fb) return false;

    const uint16_t C_BG   = 0x0000;               /* black */
    const uint16_t C_TEXT = ((0x1Fu << 11) | (0x3Fu << 5) | 0x1Fu); /* white */
    const uint16_t C_HI   = ((0x1Fu << 11) | (0x20u << 5) | 0x00u); /* yellow */
    const uint16_t C_BOX  = 0x4208;               /* dim panel */

    if (s_mode == NES_MODE_PICKER) {
        /* Fallback picker (main UI renders the full anti-aliased picker in pet_p4_renderer.c). */
        nes_fill_rect(fb, fb_width, fb_height, 0, 0, fb_width, fb_height, C_BG);
        nes_draw_text(fb, fb_width, fb_height, 24, 20, "NES GAMES", C_TEXT, 3);
        unsigned count = pet_p4_nes_rom_count();
        char buf[32];
        snprintf(buf, sizeof(buf), "%u GAMES", count);
        nes_draw_text(fb, fb_width, fb_height, 340, 24, buf, C_TEXT, 2);

        if (count == 0) {
            nes_draw_text(fb, fb_width, fb_height, 24, 120,
                          s_last_error[0] ? s_last_error : "NO ROM FOUND", C_HI, 2);
            nes_draw_text(fb, fb_width, fb_height, 24, 160,
                          "/sdcard/hachimo/NES/", C_TEXT, 1);
            return true;
        }

        /* Single column, NES_PICKER_PAGE_SIZE rows per page; left/right pages. */
        unsigned pages = (count + NES_PICKER_PAGE_SIZE - 1) / NES_PICKER_PAGE_SIZE;
        if (pages == 0) pages = 1;
        unsigned page = s_picker_cursor / NES_PICKER_PAGE_SIZE;
        unsigned first = page * NES_PICKER_PAGE_SIZE;
        snprintf(buf, sizeof(buf), "P %u/%u", page + 1, pages);
        nes_draw_text(fb, fb_width, fb_height, 510, 24, buf, C_HI, 2);

        const int row_h = 54;
        const int start_y = 80;
        for (unsigned r = 0; r < NES_PICKER_PAGE_SIZE; r++) {
            unsigned i = first + r;
            int x = 24;
            int y = start_y + (int)r * row_h;
            if (i >= count) break;
            bool selected = (i == s_picker_cursor);
            nes_fill_rect(fb, fb_width, fb_height, x - 8, y, 608, 48,
                          selected ? C_BOX : C_BG);
            if (selected) {
                nes_fill_rect(fb, fb_width, fb_height, x - 8, y, 608, 2, C_HI);
                nes_fill_rect(fb, fb_width, fb_height, x - 8, y + 46, 608, 2, C_HI);
            }
            snprintf(buf, sizeof(buf), "%02u.", i + 1);
            nes_draw_text(fb, fb_width, fb_height, x, y + 16, buf,
                          selected ? C_HI : C_TEXT, 2);
            const pet_nes_rom_entry_t *rom = pet_p4_nes_rom_at(i);
            if (rom) nes_draw_text(fb, fb_width, fb_height, x + 56, y + 16, rom->name,
                                   selected ? C_HI : C_TEXT, 2);
        }
        if (s_last_error[0])
            nes_draw_text(fb, fb_width, fb_height, 24, 412, s_last_error, C_HI, 1);
        nes_draw_text(fb, fb_width, fb_height, 24, 448,
                      "UP/DN: PICK  L/R: PAGE  A/K: LOAD  HOLD K: EXIT", C_TEXT, 1);
        return true;
    }

    return nes_draw_frame(fb, fb_width, fb_height);
}

void pet_p4_nes_set_buttons(uint8_t mask) { atomic_store(&s_buttons, mask); }
void pet_p4_nes_update_key(uint8_t mask, bool down) { pet_nes_control_key(&s_buttons, mask, down); }
void pet_p4_nes_set_direction(uint8_t mask) { pet_nes_control_direction(&s_buttons, mask); }

void pet_p4_nes_pulse_buttons(uint8_t mask, uint8_t frames)
{
    for (unsigned i = 0; i < 8; i++) {
        if (!(mask & (1u << i))) continue;
        if (frames > s_pulse_left[i]) s_pulse_left[i] = frames;
    }
}

void pet_p4_nes_request_exit(void) { s_exit_pending = true; }
bool pet_p4_nes_exit_pending(void) { return s_exit_pending; }

void pet_p4_nes_close(void)
{
    lock_take();
    s_active = false;
    s_mode = NES_MODE_IDLE;
    s_exit_pending = false;
    pet_infones_deinit();
    s_core_ready = false;
    /* Only undo a successful stop performed by this page. */
    if (s_wifi_stopped_by_nes) {
        if (esp_wifi_start() == ESP_OK && s_wifi_was_connected) (void)esp_wifi_connect();
        s_wifi_stopped_by_nes = false;
        s_wifi_was_connected = false;
    }
    if (s_audio_session_open) {
        pet_p4_audio_stream_flush();
        pet_p4_audio_stream_end();
        s_audio_session_open = false;
    }
    s_loaded_name[0] = '\0';
    s_last_error[0] = '\0';
    lock_give();
}

pet_nes_diag_t pet_p4_nes_diagnostics(void)
{
    pet_nes_diag_t d;
    d.rom_count = pet_p4_nes_rom_count();
    d.opened = s_active;
    d.loaded_name = s_loaded_name;
    d.last_error = s_last_error;
    d.frames = s_frame_index;
    return d;
}

/* --------------------- TF-card NES ROM management ------------------------ */
static FILE *s_upload_fp;
static char s_upload_name[128];
static uint32_t s_upload_expected;
static uint32_t s_upload_written;
static uint32_t s_upload_seq;
static uint8_t s_upload_head[4];

static bool valid_nes_rom_basename(const char *name)
{
    if (!name || !name[0]) return false;
    size_t len = strlen(name);
    if (len < 5 || len >= sizeof(s_upload_name) - 1) return false;
    if (name[0] == '.' || strchr(name, '/') || strchr(name, '\\') || strstr(name, "..")) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)name[i];
        if (ch < 0x20 || ch == 0x7f || ch == '"' || ch == ':' || ch == '*' || ch == '?' || ch == '<' || ch == '>' || ch == '|') {
            return false;
        }
    }
    return is_nes_ext(name);
}

static bool ensure_nes_rom_dir(char *err, size_t err_size)
{
    if (!pet_p4_sd_mounted()) {
        snprintf(err, err_size, "TF card not mounted");
        return false;
    }
    (void)mkdir("/sdcard/hachimo", 0777);
    (void)mkdir(PET_NES_ROM_DIR, 0777);
    return true;
}

void pet_p4_nes_rom_upload_abort(void)
{
    if (s_upload_fp) {
        fclose(s_upload_fp);
        s_upload_fp = NULL;
    }
    unlink(PET_NES_ROM_DIR "/.upload.tmp");
    s_upload_name[0] = '\0';
    s_upload_expected = 0;
    s_upload_written = 0;
    s_upload_seq = 0;
    memset(s_upload_head, 0, sizeof(s_upload_head));
}

bool pet_p4_nes_rom_upload_begin(const char *name, uint32_t size, char *err, size_t err_size)
{
    pet_p4_nes_rom_upload_abort();
    if (s_active) {
        snprintf(err, err_size, "exit NES emulator before managing ROMs");
        return false;
    }
    if (!ensure_nes_rom_dir(err, err_size)) return false;
    if (!valid_nes_rom_basename(name)) {
        snprintf(err, err_size, "invalid .nes file name");
        return false;
    }
    if (size < 16 || size > PET_NES_ROM_MAX) {
        snprintf(err, err_size, "ROM size out of range (16..%u bytes)", (unsigned)PET_NES_ROM_MAX);
        return false;
    }
    s_upload_fp = fopen(PET_NES_ROM_DIR "/.upload.tmp", "wb");
    if (!s_upload_fp) {
        snprintf(err, err_size, "cannot open temp file on TF card");
        return false;
    }
    snprintf(s_upload_name, sizeof(s_upload_name), "%s", name);
    s_upload_expected = size;
    s_upload_written = 0;
    s_upload_seq = 0;
    memset(s_upload_head, 0, sizeof(s_upload_head));
    return true;
}

bool pet_p4_nes_rom_upload_chunk(uint32_t seq, const uint8_t *data, size_t len, char *err, size_t err_size)
{
    if (!s_upload_fp || !data || len == 0) {
        snprintf(err, err_size, "no active ROM upload");
        return false;
    }
    if (seq != s_upload_seq) {
        snprintf(err, err_size, "unexpected chunk seq %u (expected %u)", (unsigned)seq, (unsigned)s_upload_seq);
        return false;
    }
    if (s_upload_written + (uint32_t)len > s_upload_expected) {
        pet_p4_nes_rom_upload_abort();
        snprintf(err, err_size, "ROM upload exceeds declared size");
        return false;
    }
    for (size_t i = 0; i < len && s_upload_written + (uint32_t)i < 4u; i++) {
        s_upload_head[s_upload_written + (uint32_t)i] = data[i];
    }
    if (fwrite(data, 1, len, s_upload_fp) != len) {
        pet_p4_nes_rom_upload_abort();
        snprintf(err, err_size, "TF card write failed");
        return false;
    }
    s_upload_written += (uint32_t)len;
    s_upload_seq += 1;
    return true;
}

bool pet_p4_nes_rom_upload_commit(char *err, size_t err_size)
{
    if (!s_upload_fp) {
        snprintf(err, err_size, "no active ROM upload");
        return false;
    }
    if (s_upload_written != s_upload_expected) {
        pet_p4_nes_rom_upload_abort();
        snprintf(err, err_size, "incomplete ROM upload");
        return false;
    }
    if (memcmp(s_upload_head, "NES\x1a", 4) != 0) {
        pet_p4_nes_rom_upload_abort();
        snprintf(err, err_size, "invalid iNES header (missing NES\\x1a magic)");
        return false;
    }
    fflush(s_upload_fp);
    fsync(fileno(s_upload_fp));
    fclose(s_upload_fp);
    s_upload_fp = NULL;

    char final_path[288];
    int n = snprintf(final_path, sizeof(final_path), "%s/%s", PET_NES_ROM_DIR, s_upload_name);
    if (n < 0 || (size_t)n >= sizeof(final_path)) {
        pet_p4_nes_rom_upload_abort();
        snprintf(err, err_size, "ROM path too long");
        return false;
    }
    unlink(final_path);
    if (rename(PET_NES_ROM_DIR "/.upload.tmp", final_path) != 0) {
        pet_p4_nes_rom_upload_abort();
        snprintf(err, err_size, "rename ROM on TF card failed");
        return false;
    }
    s_upload_name[0] = '\0';
    s_upload_expected = 0;
    s_upload_written = 0;
    s_upload_seq = 0;
    (void)pet_p4_nes_scan_roms();
    return true;
}

bool pet_p4_nes_rom_delete(const char *name, char *err, size_t err_size)
{
    if (s_active) {
        snprintf(err, err_size, "exit NES emulator before deleting ROMs");
        return false;
    }
    if (!ensure_nes_rom_dir(err, err_size)) return false;
    if (!valid_nes_rom_basename(name)) {
        snprintf(err, err_size, "invalid .nes file name");
        return false;
    }
    char full_path[288];
    int n = snprintf(full_path, sizeof(full_path), "%s/%s", PET_NES_ROM_DIR, name);
    if (n < 0 || (size_t)n >= sizeof(full_path)) {
        snprintf(err, err_size, "ROM path too long");
        return false;
    }
    if (unlink(full_path) != 0) {
        snprintf(err, err_size, "ROM not found or delete failed");
        return false;
    }
    (void)pet_p4_nes_scan_roms();
    return true;
}
