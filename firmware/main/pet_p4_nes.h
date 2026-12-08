/* Hachimo P4 native NES emulator page.
 * Owns InfoNES lifecycle, TF-card ROM discovery, frame stepping and drawing.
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

/* NES standard controller bits used by the device input layer. */
#define PET_NES_BTN_A       (1u << 7)
#define PET_NES_BTN_B       (1u << 6)
#define PET_NES_BTN_SELECT  (1u << 5)
#define PET_NES_BTN_START   (1u << 4)
#define PET_NES_BTN_UP      (1u << 3)
#define PET_NES_BTN_DOWN    (1u << 2)
#define PET_NES_BTN_LEFT    (1u << 1)
#define PET_NES_BTN_RIGHT   (1u << 0)

typedef struct {
    char name[96];    /* display filename (UTF-8, NUL terminated) */
    char path[288];   /* directory plus a full FAT long filename */
    uint32_t bytes;
} pet_nes_rom_entry_t;

/* Shared geometry for the 640x480 NES ROM picker (renderer + touch hit-test). */
#define PET_NES_PICKER_PAGE_SIZE      6U
#define PET_NES_PICKER_LIST_X         16
#define PET_NES_PICKER_LIST_Y         80
#define PET_NES_PICKER_CARD_W         608
#define PET_NES_PICKER_CARD_H         48
#define PET_NES_PICKER_CARD_STEP_Y    54
#define PET_NES_PICKER_PAGE_PILL_X    516
#define PET_NES_PICKER_PAGE_PILL_Y    25
#define PET_NES_PICKER_PAGE_PILL_W    96
#define PET_NES_PICKER_PAGE_PILL_H    32

/* Scan /sdcard/hachimo/NES/ for *.NES. Result lives in PSRAM; call again
 * to refresh. Returns number of games found (0 if card absent/empty). */
unsigned pet_p4_nes_scan_roms(void);
const pet_nes_rom_entry_t *pet_p4_nes_rom_at(unsigned index);
unsigned pet_p4_nes_rom_count(void);

/* Enter the NES page: scan ROMs and show the ROM picker. Returns true if at
 * least one ROM was found (picker shown). Call scan/open path from the input
 * action, then the user picks a game with the directional keys. */
bool pet_p4_nes_enter(void);

/* Load a ROM into the emulator and start playing. index refers to the scan
 * result. Returns true on success. */
bool pet_p4_nes_open(unsigned index);

/* ROM picker controls (only meaningful while the picker is shown). */
bool pet_p4_nes_picker_active(void);
void pet_p4_nes_picker_move(int dx, int dy);
bool pet_p4_nes_picker_select(unsigned index);
unsigned pet_p4_nes_picker_cursor(void);
/* Hit-test logical (640x480) touch coordinates against the current picker page.
 * Returns ROM index >= 0 on card hit, or -1 if outside cards. */
int pet_p4_nes_picker_hit(int x, int y);
/* Confirm the highlighted ROM. Returns true if a game started. */
bool pet_p4_nes_picker_confirm(void);
/* Leave the running game and return to the ROM picker. */
void pet_p4_nes_back_to_picker(void);

/* True while the NES page owns the framebuffer and audio. */
bool pet_p4_nes_active(void);
const char *pet_p4_nes_loaded_name(void);

/* Main-loop compatibility hook; the dedicated task advances frames. */
void pet_p4_nes_tick(void);

/* Draw the current frame into a 640x480 RGB565 framebuffer. Returns false if
 * no ROM is loaded. */
bool pet_p4_nes_draw(uint16_t *fb, int fb_width, int fb_height);

/* Replace the player-1 button mask. Called by the input layer on key events. */
void pet_p4_nes_set_buttons(uint8_t mask);
void pet_p4_nes_update_key(uint8_t mask, bool down);
void pet_p4_nes_set_direction(uint8_t mask);

/* Pulse one or more buttons for `frames` emulated frames, then auto-release.
 * Direction keys and face buttons use this because the P4 input layer emits
 * discrete press events rather than a held level. */
void pet_p4_nes_pulse_buttons(uint8_t mask, uint8_t frames);

/* Request exit back to the pet page (driven by long-press of joystick centre). */
void pet_p4_nes_request_exit(void);
bool pet_p4_nes_exit_pending(void);

/* Release the emulator and its PSRAM. Safe to call repeatedly. */
void pet_p4_nes_close(void);

/* Diagnostics: last scan/open result for the control/nes protocol. */
typedef struct {
    unsigned rom_count;
    bool opened;
    const char *loaded_name;
    const char *last_error;
    uint32_t frames;
} pet_nes_diag_t;
pet_nes_diag_t pet_p4_nes_diagnostics(void);

/* TF-card NES ROM management over USB/TCP protocol (/sdcard/hachimo/NES/). */
bool pet_p4_nes_rom_upload_begin(const char *name, uint32_t size, char *err, size_t err_size);
bool pet_p4_nes_rom_upload_chunk(uint32_t seq, const uint8_t *data, size_t len, char *err, size_t err_size);
bool pet_p4_nes_rom_upload_commit(char *err, size_t err_size);
void pet_p4_nes_rom_upload_abort(void);
bool pet_p4_nes_rom_delete(const char *name, char *err, size_t err_size);

#ifdef __cplusplus
}
#endif
