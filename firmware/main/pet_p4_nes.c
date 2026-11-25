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
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>

static const char *TAG = "pet_nes";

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
        ESP_LOGW(TAG, "ROM dir missing: %s", PET_NES_ROM_DIR);
        lock_give();
        return 0;
    }

    pet_nes_rom_entry_t *table = (pet_nes_rom_entry_t *)heap_caps_malloc(
        sizeof(pet_nes_rom_entry_t) * PET_NES_MAX_ROMS, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!table) {
        closedir(dir);
        lock_give();
        return 0;
    }

    struct dirent *ent;
    unsigned count = 0;
    while ((ent = readdir(dir)) != NULL && count < PET_NES_MAX_ROMS) {
        if (!is_nes_ext(ent->d_name)) continue;
        char full[96];
        snprintf(full, sizeof(full), "%s/%s", PET_NES_ROM_DIR, ent->d_name);
        struct stat st;
        if (stat(full, &st) != 0 || st.st_size < 16 || st.st_size > PET_NES_ROM_MAX) continue;

        snprintf(table[count].name, sizeof(table[count].name), "%s", ent->d_name);
        snprintf(table[count].path, sizeof(table[count].path), "%s", full);
        table[count].bytes = (uint32_t)st.st_size;
        count++;
    }
    closedir(dir);

    s_roms->entries = table;
    s_roms->count = count;
    ESP_LOGI(TAG, "found %u NES ROM(s)", count);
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

/* ------------------------------ ROM loading ------------------------------ */

bool pet_p4_nes_open(unsigned index)
{
    lock_take();
    const pet_nes_rom_entry_t *rom = pet_p4_nes_rom_at(index);
    if (!rom) { lock_give(); return false; }

    if (s_ctx) {
        xnes_ctx_free(s_ctx);
        s_ctx = NULL;
    }
    if (s_rom_buf) {
        heap_caps_free(s_rom_buf);
        s_rom_buf = NULL;
    }

    FILE *f = fopen(rom->path, "rb");
    if (!f) {
        ESP_LOGE(TAG, "open ROM failed: %s", rom->path);
        lock_give();
        return false;
    }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); lock_give(); return false; }
    long size = ftell(f);
    if (size < 16 || size > PET_NES_ROM_MAX) { fclose(f); lock_give(); return false; }
    rewind(f);

    s_rom_buf = (uint8_t *)heap_caps_malloc((size_t)size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_rom_buf) { fclose(f); lock_give(); return false; }
    size_t got = fread(s_rom_buf, 1, (size_t)size, f);
    fclose(f);
    if (got != (size_t)size) {
        heap_caps_free(s_rom_buf); s_rom_buf = NULL; lock_give(); return false;
    }

    s_ctx = xnes_ctx_alloc(s_rom_buf, got);
    if (!s_ctx) {
        ESP_LOGE(TAG, "xnes_ctx_alloc failed for %s", rom->name);
        heap_caps_free(s_rom_buf); s_rom_buf = NULL; lock_give(); return false;
    }
    xnes_reset(s_ctx);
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
    s_active = true;

    ESP_LOGI(TAG, "started %s (%u bytes)", s_loaded_name, (unsigned)got);
    lock_give();
    return true;
}

/* ------------------------------ runtime --------------------------------- */

bool pet_p4_nes_active(void) { return s_active; }
const char *pet_p4_nes_loaded_name(void) { return s_active ? s_loaded_name : ""; }

void pet_p4_nes_tick(void)
{
    if (!s_active || !s_ctx) return;

    /* Advance pulse countdowns and merge into the effective button mask. */
    uint8_t effective = s_buttons;
    for (unsigned i = 0; i < 8; i++) {
        if (s_pulse_left[i] == 0) continue;
        effective |= (uint8_t)(1u << i);
        if (--s_pulse_left[i] == 0) s_pulse_mask &= (uint8_t)~(1u << i);
    }

    xnes_controller_joystick_p1(&s_ctx->ctl, effective, ~effective & 0xFFu);
    xnes_step_frame(s_ctx);
    s_frame_index++;

    /* Drain one 20 ms audio frame (320 samples @16 kHz) to the I2S stream.
     * Open a dedicated session lazily; if another consumer owns the stream
     * (conversation/music) we wait, dropping oldest samples to bound latency. */
    const unsigned need = (unsigned)(PET_P4_AUDIO_SAMPLE_RATE / 50); /* 320 */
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
    for (unsigned i = 0; i < need; i++) {
        chunk[i] = s_audio_ring[s_audio_rd];
        s_audio_rd = (s_audio_rd + 1) % NES_AUDIO_RING_FRAMES;
    }
    pet_p4_audio_stream_push((const uint8_t *)chunk, need * sizeof(int16_t));
}

bool pet_p4_nes_draw(uint16_t *fb, int fb_width, int fb_height)
{
    if (!s_active || !s_ctx || !fb) return false;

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

    /* Clear side bars once per frame. */
    for (int y = 0; y < fb_height; y++) {
        uint16_t *row = fb + (size_t)y * fb_width;
        for (int x = 0; x < fb_width; x++) row[x] = 0x0000u;
    }

    for (int y = 0; y < src_h; y++) {
        uint16_t *dst0 = fb + (size_t)(oy + y * scale) * fb_width + ox;
        uint16_t *dst1 = (scale == 2 && oy + y * 2 + 1 < fb_height)
                       ? fb + (size_t)(oy + y * 2 + 1) * fb_width + ox : NULL;
        for (int x = 0; x < src_w; x++) {
            uint16_t c = rgb888_to_rgb565(xnes_get_pixel(s_ctx, x, y));
            if (scale == 1) {
                dst0[x] = c;
            } else {
                dst0[x * 2] = c;
                dst0[x * 2 + 1] = c;
                if (dst1) { dst1[x * 2] = c; dst1[x * 2 + 1] = c; }
            }
        }
    }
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
    lock_give();
}
