/* Hachimo P4 native NES emulator page - implementation.
 *
 * Design notes:
 *  - libxnes is vendored under components/libxnes (MIT). All its heap traffic
 *    is redirected to PSRAM, so no internal-static budget is consumed.
 *  - The ROM is read once from the TF card into a PSRAM buffer; xnes_ctx_alloc
 *    parses the iNES header and copies PRG/CHR into PSRAM as well.
 *  - Frame stepping happens on the main loop (pet_p4_nes_tick) at ~60 Hz,
 *    which keeps emulated frames and framebuffer writes in the same context.
 *  - Input is injected directly by the input layer via pet_p4_nes_set_buttons();
 *    the global binding table is bypassed entirely while this page is active.
 *  - A long press of the joystick centre key sets the exit flag; the main loop
 *    switches screen_page back to "main" and calls pet_p4_nes_close().
 */

#include "pet_p4_nes.h"
#include "pet_p4_audio.h"
#include "xnes.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_cpu.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>

static const char *TAG = "pet_nes";

/* Filled by the vendored core when built with XNES_PROFILE. */
extern uint32_t g_xnes_prof_cycles[4];
extern uint32_t g_xnes_ppu_prof[4];

/* Filled by the vendored core when built with XNES_PROFILE. */
extern uint32_t g_xnes_prof_cycles[4];
extern uint32_t g_xnes_ppu_prof[4];

#define PET_NES_ROM_DIR   "/sdcard/hachimo/NES"
#define PET_NES_MAX_ROMS  64
#define PET_NES_ROM_MAX   (1024u * 1024u)   /* 1 MiB covers virtually all iNES carts */

/* Largest ROM payload is <1 MiB; scan table is small. Both live in PSRAM via
 * static pointers allocated lazily, never as internal-RAM statics. */
typedef struct {
    pet_nes_rom_entry_t *entries;
    unsigned count;
} nes_rom_list_t;

static nes_rom_list_t *s_roms;              /* PSRAM */
static struct xnes_ctx_t *s_ctx;            /* PSRAM (libxnes allocator) */
static uint8_t *s_rom_buf;                  /* PSRAM, ROM image for xnes_ctx_alloc */
static uint8_t s_buttons;                   /* player-1 mask (tiny, internal is fine) */
static uint8_t s_pulse_mask;                /* bits currently pulsing */
static uint8_t s_pulse_left[8];             /* frames remaining per bit index */
static volatile bool s_exit_pending;
static volatile bool s_active;
static uint32_t s_frame_index;
static char s_loaded_name[13];
static char s_last_error[96];

/* UI mode: ROM picker vs. running game. */
typedef enum { NES_MODE_IDLE = 0, NES_MODE_PICKER, NES_MODE_PLAY } nes_mode_t;
static nes_mode_t s_mode;
static unsigned s_picker_cursor;
#define NES_PICKER_PAGE_SIZE 10   /* one column, 10 rows per page */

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
static uint16_t s_pal565[64];             /* RGB888 palette -> RGB565 LUT */
static volatile int s_snap_latest = -1;   /* index of newest ready snapshot */
static volatile unsigned s_snap_seq;      /* publish counter (diagnostics) */
static bool s_need_clear = true;          /* full-screen clear pending */

/* Performance counters, printed every 2 s while playing. */
static uint32_t s_perf_frames;        /* emulated frames in this window */
static uint64_t s_perf_step_us;       /* sum of xnes_step_frame() time */
static uint64_t s_perf_step_cycles;   /* CPU cycles burned inside step */
static uint32_t s_perf_step_max_us;
static uint32_t s_perf_conv_us;       /* sum of snapshot conversion time */
static uint32_t s_perf_conv_max_us;
static uint64_t s_perf_window_us;
static volatile uint32_t s_perf_draw_us;      /* last full draw cost */
static volatile uint32_t s_perf_draw_max_us;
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
  ['A']={0x7E,0x11,0x11,0x11,0x7E}, ['B']={0x7F,0x49,0x49,0x49,0x36},
  ['C']={0x3E,0x41,0x41,0x41,0x22}, ['D']={0x7F,0x41,0x41,0x22,0x1C},
  ['E']={0x7F,0x49,0x49,0x49,0x41}, ['F']={0x7F,0x09,0x09,0x09,0x01},
  ['G']={0x3E,0x41,0x49,0x49,0x7A}, ['H']={0x7F,0x08,0x08,0x08,0x7F},
  ['I']={0x00,0x41,0x7F,0x41,0x00}, ['J']={0x20,0x40,0x41,0x3F,0x01},
  ['K']={0x7F,0x08,0x14,0x22,0x41}, ['L']={0x7F,0x40,0x40,0x40,0x40},
  ['M']={0x7F,0x02,0x0C,0x02,0x7F}, ['N']={0x7F,0x04,0x08,0x10,0x7F},
  ['O']={0x3E,0x41,0x41,0x41,0x3E}, ['P']={0x7F,0x09,0x09,0x09,0x06},
  ['Q']={0x3E,0x41,0x51,0x21,0x5E}, ['R']={0x7F,0x09,0x19,0x29,0x46},
  ['S']={0x46,0x49,0x49,0x49,0x31}, ['T']={0x01,0x01,0x7F,0x01,0x01},
  ['U']={0x3F,0x40,0x40,0x40,0x3F}, ['V']={0x1F,0x20,0x40,0x20,0x1F},
  ['W']={0x7F,0x20,0x18,0x20,0x7F}, ['X']={0x63,0x14,0x08,0x14,0x63},
  ['Y']={0x07,0x08,0x70,0x08,0x07}, ['Z']={0x61,0x51,0x49,0x45,0x43},
  ['0']={0x3E,0x51,0x49,0x45,0x3E}, ['1']={0x00,0x42,0x7F,0x40,0x00},
  ['2']={0x42,0x61,0x51,0x49,0x46}, ['3']={0x21,0x41,0x45,0x4B,0x31},
  ['4']={0x18,0x14,0x12,0x7F,0x10}, ['5']={0x27,0x45,0x45,0x45,0x39},
  ['6']={0x3C,0x4A,0x49,0x49,0x30}, ['7']={0x01,0x71,0x09,0x05,0x03},
  ['8']={0x36,0x49,0x49,0x49,0x36}, ['9']={0x06,0x49,0x49,0x29,0x1E},
  ['.']={0x00,0x60,0x60,0x00,0x00}, ['_']={0x40,0x40,0x40,0x40,0x40},
  ['-']={0x08,0x08,0x08,0x08,0x08},
};
/* Glyph table is sparse (designated initialisers); derive its true size. */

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
    if (k >= sizeof(nes_font) / sizeof(nes_font[0])) return;
    const uint8_t *g = nes_font[k];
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
/* libxnes calls nes_audio_cb() at PET_P4_AUDIO_SAMPLE_RATE (16 kHz) with a
 * single float in [-1,1]. We accumulate int16 mono samples in a PSRAM ring.
 * pet_p4_nes_tick() drains complete 20 ms frames to the shared I2S path via a
 * dedicated stream session. Audio is optional: if the stream session cannot be
 * acquired (e.g. a conversation is active) samples are dropped, never queued. */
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

static void nes_audio_cb(void *data, float sample)
{
    (void)data;
    if (!s_audio_ring) return;
    if (sample > 1.0f) sample = 1.0f;
    if (sample < -1.0f) sample = -1.0f;
    int32_t v = (int32_t)(sample * 32767.0f);
    unsigned wr = s_audio_wr;
    unsigned next = (wr + 1) % NES_AUDIO_RING_FRAMES;
    if (next != s_audio_rd) {
        s_audio_ring[wr] = (int16_t)v;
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

unsigned pet_p4_nes_scan_roms(void)
{
    lock_take();

    if (s_roms) {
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
        snprintf(s_last_error, sizeof(s_last_error), "cannot open dir %s (check TF mount)", PET_NES_ROM_DIR);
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
        char full[96];
        snprintf(full, sizeof(full), "%s/%s", PET_NES_ROM_DIR, ent->d_name);
        struct stat st;
        if (stat(full, &st) != 0 || st.st_size < 16 || st.st_size > PET_NES_ROM_MAX) {
            skipped++;
            continue;
        }
        snprintf(table[count].name, sizeof(table[count].name), "%s", ent->d_name);
        snprintf(table[count].path, sizeof(table[count].path), "%s", full);
        table[count].bytes = (uint32_t)st.st_size;
        count++;
    }
    closedir(dir);

    s_roms->entries = table;
    s_roms->count = count;
    if (count == 0) {
        snprintf(s_last_error, sizeof(s_last_error),
                 "0 ROMs in %s (skipped=%u)", PET_NES_ROM_DIR, skipped);
    } else {
        s_last_error[0] = '\0';
    }
    ESP_LOGI(TAG, "found %u NES ROM(s) (skipped %u)", count, skipped);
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
    /* Single-column list: up/down move one game; left/right turn a page. */
    int cur = (int)s_picker_cursor;
    if (dy < 0) cur -= 1;
    else if (dy > 0) cur += 1;
    else if (dx < 0) cur -= NES_PICKER_PAGE_SIZE;
    else if (dx > 0) cur += NES_PICKER_PAGE_SIZE;
    if (cur < 0) cur = 0;
    if (cur >= (int)count) cur = (int)count - 1;
    s_picker_cursor = (unsigned)cur;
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
    lock_give();
}

/* ------------------------------ ROM loading ------------------------------ */

bool pet_p4_nes_open(unsigned index)
{
    lock_take();
    s_last_error[0] = '\0';
    const pet_nes_rom_entry_t *rom = pet_p4_nes_rom_at(index);
    if (!rom) {
        snprintf(s_last_error, sizeof(s_last_error), "no ROM at index %u (count=%u)", index, pet_p4_nes_rom_count());
        lock_give(); return false;
    }

    if (s_ctx) { xnes_ctx_free(s_ctx); s_ctx = NULL; }
    if (s_rom_buf) { heap_caps_free(s_rom_buf); s_rom_buf = NULL; }

    FILE *f = fopen(rom->path, "rb");
    if (!f) {
        snprintf(s_last_error, sizeof(s_last_error), "fopen failed: %s", rom->path);
        ESP_LOGE(TAG, "%s", s_last_error);
        lock_give(); return false;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        snprintf(s_last_error, sizeof(s_last_error), "fseek failed: %s", rom->path);
        fclose(f); lock_give(); return false;
    }
    long size = ftell(f);
    if (size < 16 || size > PET_NES_ROM_MAX) {
        snprintf(s_last_error, sizeof(s_last_error), "bad ROM size %ld: %s", size, rom->name);
        fclose(f); lock_give(); return false;
    }
    rewind(f);

    s_rom_buf = (uint8_t *)heap_caps_malloc((size_t)size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_rom_buf) {
        snprintf(s_last_error, sizeof(s_last_error), "PSRAM alloc failed (%ld bytes, free=%u)", size,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        fclose(f); lock_give(); return false;
    }
    size_t got = fread(s_rom_buf, 1, (size_t)size, f);
    fclose(f);
    if (got != (size_t)size) {
        snprintf(s_last_error, sizeof(s_last_error), "short read %u/%ld", (unsigned)got, size);
        heap_caps_free(s_rom_buf); s_rom_buf = NULL; lock_give(); return false;
    }

    s_ctx = xnes_ctx_alloc(s_rom_buf, got);
    if (!s_ctx) {
        snprintf(s_last_error, sizeof(s_last_error), "xnes_ctx_alloc rejected %s (bad iNES header or mapper?)", rom->name);
        ESP_LOGE(TAG, "%s", s_last_error);
        heap_caps_free(s_rom_buf); s_rom_buf = NULL; lock_give(); return false;
    }
    xnes_reset(s_ctx);
    /* Build the RGB565 palette LUT once: the stepper converts a whole NES
     * frame with a single lookup per pixel instead of per-pixel float math. */
    for (unsigned i = 0; i < 64; i++) s_pal565[i] = rgb888_to_rgb565(s_ctx->palette[i]);
    /* Triple-buffer snapshots (PSRAM); allocated lazily and kept across games
     * so ROM switching does not fragment the heap. */
    if (!s_snap[0]) {
        for (int i = 0; i < NES_SNAP_BUFS; i++) {
            s_snap[i] = (uint16_t *)heap_caps_malloc(NES_SNAP_PIX * sizeof(uint16_t),
                                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!s_snap[i]) break;
        }
        if (!s_snap[NES_SNAP_BUFS - 1]) {
            snprintf(s_last_error, sizeof(s_last_error), "snapshot buffers not allocated");
            xnes_ctx_free(s_ctx); s_ctx = NULL;
            heap_caps_free(s_rom_buf); s_rom_buf = NULL;
            lock_give(); return false;
        }
        for (int i = 0; i < NES_SNAP_BUFS; i++) {
            memset(s_snap[i], 0, NES_SNAP_PIX * sizeof(uint16_t));
        }
    }
    s_snap_latest = 0;
    s_snap_seq = 0;
    s_need_clear = true;
    s_perf_frames = 0;
    s_perf_step_us = 0;
    s_perf_step_cycles = 0;
    s_perf_step_max_us = 0;
    s_perf_conv_us = 0;
    s_perf_conv_max_us = 0;
    s_perf_window_us = (uint64_t)esp_timer_get_time();
    s_perf_draw_us = 0;
    s_perf_draw_max_us = 0;
    s_perf_draw_count = 0;
    /* Audio: libxnes emits one float sample per callback at the requested rate.
     * We collect them in a PSRAM ring (see nes_audio_cb) and drain to the
     * existing I2S/ES8311 path from pet_p4_nes_tick(). */
    nes_audio_reset();
    xnes_set_audio(s_ctx, NULL, nes_audio_cb, PET_P4_AUDIO_SAMPLE_RATE);

    s_buttons = 0;
    s_pulse_mask = 0;
    memset(s_pulse_left, 0, sizeof(s_pulse_left));
    s_frame_index = 0;
    s_exit_pending = false;
    snprintf(s_loaded_name, sizeof(s_loaded_name), "%s", rom->name);
    s_mode = NES_MODE_PLAY;
    s_active = true;

    ESP_LOGI(TAG, "started %s (%u bytes)", s_loaded_name, (unsigned)got);
    ESP_LOGI(TAG,
             "placement ctx=%s (%uB) front=%s back=%s chr=%s | free internal=%uK psram=%uK",
             esp_ptr_internal(s_ctx) ? "IRAM" : "PSRAM",
             (unsigned)sizeof(struct xnes_ctx_t),
             s_ctx->ppu.front_buf && esp_ptr_internal(s_ctx->ppu.front_buf) ? "IRAM" : "PSRAM",
             s_ctx->ppu.back_buf && esp_ptr_internal(s_ctx->ppu.back_buf) ? "IRAM" : "PSRAM",
             (s_ctx->cartridge && s_ctx->cartridge->chr_rom && esp_ptr_internal(s_ctx->cartridge->chr_rom)) ? "IRAM" : "PSRAM",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) / 1024));
    lock_give();

    /* Start the steady-cadence emulation task once. */
    if (!s_emu_task) {
        xTaskCreate(nes_emulation_task, "nes-emu", 4096, NULL, tskIDLE_PRIORITY + 5, &s_emu_task);
    }
    return true;
}

/* ------------------------------ runtime --------------------------------- */

bool pet_p4_nes_active(void) { return s_active; }
const char *pet_p4_nes_loaded_name(void) { return s_active ? s_loaded_name : ""; }

/* Step one emulated frame. Called only by the dedicated 60 Hz task. */
static void nes_step_frame(void)
{
    if (!s_active || s_mode != NES_MODE_PLAY || !s_ctx) return;

    /* Advance pulse countdowns and merge into the effective button mask. */
    uint8_t effective = s_buttons;
    for (unsigned i = 0; i < 8; i++) {
        if (s_pulse_left[i] == 0) continue;
        effective |= (uint8_t)(1u << i);
        if (--s_pulse_left[i] == 0) s_pulse_mask &= (uint8_t)~(1u << i);
    }

    xnes_controller_joystick_p1(&s_ctx->ctl, effective, ~effective & 0xFFu);

    int64_t t0 = esp_timer_get_time();
    uint32_t cycle0 = (uint32_t)esp_cpu_get_cycle_count();
    xnes_step_frame(s_ctx);
    uint32_t cycle1 = (uint32_t)esp_cpu_get_cycle_count();
    int64_t t1 = esp_timer_get_time();
    s_frame_index++;

    uint32_t step_us = (uint32_t)(t1 - t0);
    /* Cycles actually burned vs. wall time tells apart "the core is slow" from
     * "the core is being preempted": at 400 MHz the two should match. */
    uint32_t step_cycles = cycle1 - cycle0;
    s_perf_step_us += step_us;
    s_perf_step_cycles += step_cycles;
    if (step_us > s_perf_step_max_us) s_perf_step_max_us = step_us;
    s_perf_frames++;

    /* Publish an RGB565 snapshot of the finished frame. Written into a buffer
     * that no reader owns (triple buffering), so the renderer can blit without
     * ever taking s_lock. */
    if (s_snap[0]) {
        int wr = (s_snap_latest < 0) ? 0 : (s_snap_latest + 1) % NES_SNAP_BUFS;
        const uint8_t *src = s_ctx->ppu.front;
        uint16_t *dst = s_snap[wr];
        for (int i = 0; i < NES_SNAP_PIX; i++) dst[i] = s_pal565[src[i] & 0x3Fu];
        int64_t t2 = esp_timer_get_time();
        uint32_t conv_us = (uint32_t)(t2 - t1);
        s_perf_conv_us += conv_us;
        if (conv_us > s_perf_conv_max_us) s_perf_conv_max_us = conv_us;
        s_snap_latest = wr;
        s_snap_seq++;
    }

    /* Drain exactly as many samples as one emulated frame produced, not a
     * fixed 20 ms chunk: at 59.94 fps that is ~266.7 samples, and pushing a
     * fixed 320 made audio burst/starve every few frames. */
    static unsigned audio_frac;   /* 1/256 sample accumulator */
    audio_frac += (unsigned)((PET_P4_AUDIO_SAMPLE_RATE * 256u) / 60u);
    unsigned need = audio_frac >> 8;
    audio_frac &= 0xFFu;
    if (need == 0) return;

    unsigned avail = (s_audio_wr + NES_AUDIO_RING_FRAMES - s_audio_rd) % NES_AUDIO_RING_FRAMES;
    if (avail < need) return;

    if (!s_audio_session_open) {
        if (pet_p4_audio_stream_begin("nes-page") != ESP_OK) {
            /* Could not acquire the shared audio path; drop to avoid growth. */
            s_audio_rd = s_audio_wr;
            return;
        }
        s_audio_session_open = true;
    }
    if (!pet_p4_audio_stream_matches("nes-page")) {
        s_audio_rd = s_audio_wr;
        return;
    }

    static int16_t chunk[PET_P4_AUDIO_SAMPLE_RATE / 50]; /* 640 B, internal static */
    if (need > sizeof(chunk) / sizeof(chunk[0])) need = sizeof(chunk) / sizeof(chunk[0]);
    for (unsigned i = 0; i < need; i++) {
        chunk[i] = s_audio_ring[s_audio_rd];
        s_audio_rd = (s_audio_rd + 1) % NES_AUDIO_RING_FRAMES;
    }
    pet_p4_audio_stream_push((const uint8_t *)chunk, need * sizeof(int16_t));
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
        uint32_t xnes_total = g_xnes_prof_cycles[3] ? g_xnes_prof_cycles[3] : 1;
        ESP_LOGI(TAG, "split cpu=%u%% ppu=%u%% apu=%u%% (Mcyc c=%u p=%u a=%u)",
                 (unsigned)((uint64_t)g_xnes_prof_cycles[0] * 100ULL / xnes_total),
                 (unsigned)((uint64_t)g_xnes_prof_cycles[1] * 100ULL / xnes_total),
                 (unsigned)((uint64_t)g_xnes_prof_cycles[2] * 100ULL / xnes_total),
                 (unsigned)(g_xnes_prof_cycles[0] / 1000000U),
                 (unsigned)(g_xnes_prof_cycles[1] / 1000000U),
                 (unsigned)(g_xnes_prof_cycles[2] / 1000000U));
        {
            uint32_t pt = g_xnes_ppu_prof[0] + g_xnes_ppu_prof[1] + g_xnes_ppu_prof[2];
            if (!pt) pt = 1;
            ESP_LOGI(TAG, "ppu split tick=%u%% pixel=%u%% fetch=%u%% (Mcyc t=%u px=%u f=%u)",
                     (unsigned)((uint64_t)g_xnes_ppu_prof[0] * 100ULL / pt),
                     (unsigned)((uint64_t)g_xnes_ppu_prof[1] * 100ULL / pt),
                     (unsigned)((uint64_t)g_xnes_ppu_prof[2] * 100ULL / pt),
                     (unsigned)(g_xnes_ppu_prof[0] / 1000000U),
                     (unsigned)(g_xnes_ppu_prof[1] / 1000000U),
                     (unsigned)(g_xnes_ppu_prof[2] / 1000000U));
            memset(g_xnes_ppu_prof, 0, sizeof(g_xnes_ppu_prof));
        }
        memset(g_xnes_prof_cycles, 0, sizeof(g_xnes_prof_cycles));
        ESP_LOGI(TAG,
                 "perf %.1f fps | step avg %.2f ms max %.2f (%u Mcyc/frame, %u MHz eff) | conv avg %.2f ms | draw avg %.1f ms (%u)",
                 (double)n * 1000000.0 / (double)elapsed,
                 (double)s_perf_step_us / (double)n / 1000.0,
                 (double)s_perf_step_max_us / 1000.0,
                 (unsigned)(s_perf_step_cycles / (uint64_t)n / 1000000ULL),
                 (unsigned)((double)s_perf_step_cycles / ((double)s_perf_step_us > 0.0 ? (double)s_perf_step_us : 1.0)),
                 (double)s_perf_conv_us / (double)n / 1000.0,
                 s_perf_draw_count ? (double)s_perf_draw_us / (double)s_perf_draw_count / 1000.0 : 0.0,
                 s_perf_draw_count);
    } else {
        ESP_LOGW(TAG, "perf: no frames emulated in last %u ms (stalled)",
                 (unsigned)(elapsed / 1000ULL));
    }
    s_perf_frames = 0;
    s_perf_step_us = 0;
    s_perf_step_cycles = 0;
    s_perf_step_max_us = 0;
    s_perf_conv_us = 0;
    s_perf_conv_max_us = 0;
    s_perf_draw_us = 0;
    s_perf_draw_max_us = 0;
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
        if (s_mode != NES_MODE_PLAY || !s_ctx) {
            next_us = 0;
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (!next_us || next_us < now - frame_us) next_us = now;
        if (now >= next_us) {
            lock_take();
            nes_step_frame();
            lock_give();
            next_us += frame_us;
            /* Fell behind by a whole frame (load spike): resync rather than
             * sprinting to catch up, which would garble audio and inputs. */
            int64_t after = esp_timer_get_time();
            if (next_us < after) next_us = after + frame_us;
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

bool pet_p4_nes_draw(uint16_t *fb, int fb_width, int fb_height)
{
    if (!s_active || !fb) return false;

    const uint16_t C_BG   = 0x0000;               /* black */
    const uint16_t C_TEXT = ((0x1Fu << 11) | (0x3Fu << 5) | 0x1Fu); /* white */
    const uint16_t C_HI   = ((0x1Fu << 11) | (0x20u << 5) | 0x00u); /* yellow */
    const uint16_t C_BOX  = 0x4208;               /* dim panel */

    if (s_mode == NES_MODE_PICKER) {
        /* Clear */
        nes_fill_rect(fb, fb_width, fb_height, 0, 0, fb_width, fb_height, C_BG);
        nes_draw_text(fb, fb_width, fb_height, 24, 20, "NES GAMES", C_TEXT, 3);
        unsigned count = pet_p4_nes_rom_count();
        char buf[16];
        snprintf(buf, sizeof(buf), "%u GAMES", count);
        nes_draw_text(fb, fb_width, fb_height, 400, 24, buf, C_TEXT, 2);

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
        snprintf(buf, sizeof(buf), "PAGE %u/%u", page + 1, pages);
        nes_draw_text(fb, fb_width, fb_height, 430, 24, buf, C_HI, 2);

        const int row_h = 36;
        const int start_y = 76;
        for (unsigned r = 0; r < NES_PICKER_PAGE_SIZE; r++) {
            unsigned i = first + r;
            int x = 24;
            int y = start_y + (int)r * row_h;
            if (i >= count) break;
            bool selected = (i == s_picker_cursor);
            nes_fill_rect(fb, fb_width, fb_height, x - 4, y - 4, 560, row_h - 4,
                          selected ? C_BOX : C_BG);
            if (selected) {
                nes_fill_rect(fb, fb_width, fb_height, x - 4, y - 4, 560, 2, C_HI);
                nes_fill_rect(fb, fb_width, fb_height, x - 4, y + row_h - 8, 560, 2, C_HI);
            }
            snprintf(buf, sizeof(buf), "%2u.", i + 1);
            nes_draw_text(fb, fb_width, fb_height, x, y, buf,
                          selected ? C_HI : C_TEXT, 2);
            const pet_nes_rom_entry_t *rom = pet_p4_nes_rom_at(i);
            if (rom) nes_draw_text(fb, fb_width, fb_height, x + 66, y, rom->name,
                                   selected ? C_HI : C_TEXT, 2);
        }
        nes_draw_text(fb, fb_width, fb_height, 24, 448,
                      "UP/DN: PICK  L/R: PAGE  A/START: LOAD  HOLD K: EXIT", C_TEXT, 1);
        return true;
    }

    /* Play mode: blit the newest published snapshot. No emulator lock is taken
     * here on purpose - a 640x480 scale + panel rotation costs tens of ms and
     * must never stall the 60 Hz stepper. */
    int rd = s_snap_latest;
    if (!s_snap[0] || rd < 0) return false;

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

    uint32_t draw_us = (uint32_t)(esp_timer_get_time() - draw_t0);
    s_perf_draw_us += draw_us;
    if (draw_us > s_perf_draw_max_us) s_perf_draw_max_us = draw_us;
    s_perf_draw_count++;
    return true;
}

void pet_p4_nes_set_buttons(uint8_t mask) { s_buttons = mask & 0xFFu; }

void pet_p4_nes_pulse_buttons(uint8_t mask, uint8_t frames)
{
    for (unsigned i = 0; i < 8; i++) {
        if (!(mask & (1u << i))) continue;
        if (frames > s_pulse_left[i]) s_pulse_left[i] = frames;
        s_pulse_mask |= (uint8_t)(1u << i);
    }
}

void pet_p4_nes_request_exit(void) { s_exit_pending = true; }
bool pet_p4_nes_exit_pending(void) { return s_exit_pending; }

void pet_p4_nes_close(void)
{
    lock_take();
    s_active = false;
    s_exit_pending = false;
    if (s_ctx) { xnes_ctx_free(s_ctx); s_ctx = NULL; }
    if (s_rom_buf) { heap_caps_free(s_rom_buf); s_rom_buf = NULL; }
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
    d.opened = s_active && s_ctx != NULL;
    d.loaded_name = s_loaded_name;
    d.last_error = s_last_error;
    d.frames = s_frame_index;
    return d;
}
