/* Hachimo P4 native NES emulator page.
 * Owns libxnes lifecycle, TF-card ROM discovery, frame stepping and drawing.
 * Input is injected by the input layer (never via the global binding table);
 * a long press of the joystick centre key requests exit back to the pet page.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* NES standard controller bits (match libxnes XNES_JOYSTICK_*). */
#define PET_NES_BTN_A       (1u << 7)
#define PET_NES_BTN_B       (1u << 6)
#define PET_NES_BTN_SELECT  (1u << 5)
#define PET_NES_BTN_START   (1u << 4)
#define PET_NES_BTN_UP      (1u << 3)
#define PET_NES_BTN_DOWN    (1u << 2)
#define PET_NES_BTN_LEFT    (1u << 1)
#define PET_NES_BTN_RIGHT   (1u << 0)

typedef struct {
    char name[13];    /* 8.3 short name, NUL terminated */
    char path[80];    /* full /sdcard/... path */
    uint32_t bytes;
} pet_nes_rom_entry_t;

/* Scan /sdcard/hachimo/NES/ for *.NES. Result lives in PSRAM; call again
 * to refresh. Returns number of games found (0 if card absent/empty). */
unsigned pet_p4_nes_scan_roms(void);
const pet_nes_rom_entry_t *pet_p4_nes_rom_at(unsigned index);
unsigned pet_p4_nes_rom_count(void);

/* Load a ROM into the emulator and start the page. index refers to the scan
 * result. Returns true on success. */
bool pet_p4_nes_open(unsigned index);

/* True while the NES page owns the framebuffer and audio. */
bool pet_p4_nes_active(void);
const char *pet_p4_nes_loaded_name(void);

/* Advance exactly one emulated frame. Call from the main loop at ~60 Hz. */
void pet_p4_nes_tick(void);

/* Draw the current frame into a 640x480 RGB565 framebuffer. Returns false if
 * no ROM is loaded. */
bool pet_p4_nes_draw(uint16_t *fb, int fb_width, int fb_height);

/* Replace the player-1 button mask. Called by the input layer on key events. */
void pet_p4_nes_set_buttons(uint8_t mask);

/* Pulse one or more buttons for `frames` emulated frames, then auto-release.
 * Direction keys and face buttons use this because the P4 input layer emits
 * discrete press events rather than a held level. */
void pet_p4_nes_pulse_buttons(uint8_t mask, uint8_t frames);

/* Request exit back to the pet page (driven by long-press of joystick centre). */
void pet_p4_nes_request_exit(void);
bool pet_p4_nes_exit_pending(void);

/* Release the emulator and its PSRAM. Safe to call repeatedly. */
void pet_p4_nes_close(void);

#ifdef __cplusplus
}
#endif
