/* Platform glue for the vendored InfoNES core.
 *
 * InfoNES keeps all machine-dependent work behind InfoNES_System.h, so this
 * file is the entire port: ROM loading, frame handoff, pad state, audio and
 * the few libc shims. The 256x240 output frame is already RGB565, which is
 * exactly what the display path wants (no palette conversion step).
 */
#include "InfoNES.h"
#include "InfoNES_System.h"
#include "InfoNES_pAPU.h"

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

/* The host registers a sink so this component stays independent of main. */
typedef void (*infones_audio_sink_t)(short sample);
infones_audio_sink_t g_infones_audio_sink;

#define INFONES_OUT_RATE 16000

static const char *TAG = "infones";

/* Defined in InfoNES_pAPU.cpp but not exposed by its header. */
extern unsigned int ApuSampleRate;
extern unsigned int ApuSamplesPerSync;

/* NES 2C02 palette in RGB565 (the same table InfoNES ships). */
WORD NesPalette[64] = {
    0x39ce, 0x1071, 0x0015, 0x2013, 0x440e, 0x5402, 0x5000, 0x3c20,
    0x20a0, 0x0100, 0x0140, 0x00e2, 0x0ceb, 0x0000, 0x0000, 0x0000,
    0x5ef7, 0x01dd, 0x10fd, 0x401e, 0x5c17, 0x700b, 0x6ca0, 0x6521,
    0x45c0, 0x0240, 0x02a0, 0x0247, 0x0211, 0x0000, 0x0000, 0x0000,
    0x7fff, 0x1eff, 0x2e5f, 0x223f, 0x79ff, 0x7dd6, 0x7dcc, 0x7e67,
    0x7ae7, 0x4342, 0x2769, 0x2ff3, 0x03bb, 0x0000, 0x0000, 0x0000,
    0x7fff, 0x579f, 0x635f, 0x6b3f, 0x7f1f, 0x7f1b, 0x7ef6, 0x7f75,
    0x7f94, 0x73f4, 0x57d7, 0x5bf9, 0x4ffe, 0x0000, 0x0000, 0x0000
};

/* The host registers a sink so this component stays independent of main. */
typedef void (*infones_audio_sink_t)(short sample);

/* Frame handoff: bumped from InfoNES_LoadFrame(), consumed by the stepper. */
volatile unsigned int g_infones_frames;
volatile unsigned int g_infones_pad1;

/* ---- flat C interface: the core is C++, the firmware page is C ---- */
extern "C" {

void pet_infones_init(void) { InfoNES_Init(); }
int pet_infones_load(const char *pszPath) { return InfoNES_Load(pszPath); }
void pet_infones_cycle(void) { InfoNES_Cycle(); }
void pet_infones_release(void) { InfoNES_ReleaseRom(); }
const unsigned short *pet_infones_frame(void) { return WorkFrame; }
void pet_infones_set_pad(unsigned int mask) { g_infones_pad1 = mask; }
unsigned int pet_infones_frame_count(void) { return g_infones_frames; }
void pet_infones_set_audio_sink(void (*sink)(short)) { g_infones_audio_sink = sink; }

}

/* ---------------------------------------------------------------- ROM ---- */

int InfoNES_ReadRom(const char *pszFileName)
{
    FILE *fp = fopen(pszFileName, "rb");
    if (!fp) {
        ESP_LOGE(TAG, "open failed: %s", pszFileName);
        return -1;
    }

    /* The header goes straight into NesHeader and ROM must point at PRG data
     * only: mapper bank offsets are raw (ROM + 0x4000 ...), so leaving the
     * 16-byte header in the buffer shifts every bank and the RESET vector
     * reads garbage - the CPU then jumps off into the weeds at boot. */
    if (fread(&NesHeader, sizeof(NesHeader), 1, fp) != 1) { fclose(fp); return -1; }
    if (memcmp(NesHeader.byID, "NES\x1a", 4) != 0) {
        ESP_LOGE(TAG, "not an iNES image: %s", pszFileName);
        fclose(fp);
        return -1;
    }

    memset(SRAM, 0, SRAM_SIZE);

    /* Trainer occupies 512 bytes between header and PRG. */
    if (NesHeader.byInfo1 & 4)
        fread(&SRAM[0x1000], 512, 1, fp);

    size_t prg = (size_t)NesHeader.byRomSize * 0x4000u;
    ROM = (BYTE *)heap_caps_malloc(prg, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!ROM) { fclose(fp); return -1; }
    if (fread(ROM, 0x4000, NesHeader.byRomSize, fp) != (size_t)NesHeader.byRomSize) {
        heap_caps_free(ROM); ROM = NULL;
        fclose(fp);
        return -1;
    }

    if (NesHeader.byVRomSize > 0) {
        size_t chr = (size_t)NesHeader.byVRomSize * 0x2000u;
        VROM = (BYTE *)heap_caps_malloc(chr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!VROM) { fclose(fp); return -1; }
        if (fread(VROM, 0x2000, NesHeader.byVRomSize, fp) != (size_t)NesHeader.byVRomSize) {
            heap_caps_free(VROM); VROM = NULL;
            fclose(fp);
            return -1;
        }
    }

    fclose(fp);
    return 0;
}

void InfoNES_ReleaseRom(void)
{
    if (ROM) { heap_caps_free(ROM); ROM = NULL; }
    if (VROM) { heap_caps_free(VROM); VROM = NULL; }
}

/* -------------------------------------------------------------- frame ---- */

void InfoNES_LoadFrame(void)
{
    g_infones_frames++;
}

void InfoNES_PadState(DWORD *pdwPad1, DWORD *pdwPad2, DWORD *pdwSystem)
{
    *pdwPad1 = g_infones_pad1;
    *pdwPad2 = 0;
    *pdwSystem = 0;
}

/* --------------------------------------------------------------- misc ---- */

int InfoNES_Menu(void) { return 0; }

void *InfoNES_MemoryCopy(void *dest, const void *src, int count)
{
    return memcpy(dest, src, (size_t)count);
}

void *InfoNES_MemorySet(void *dest, int c, int count)
{
    return memset(dest, c, (size_t)count);
}

void InfoNES_DebugPrint(char *pszMsg) { ESP_LOGI(TAG, "%s", pszMsg); }
void InfoNES_Wait(void) {}

void InfoNES_MessageBox(char *pszMsg, ...)
{
    /* Flash budget is at its limit; the caller already reports the reason
     * through s_last_error, so skip the formatted copy here. */
    (void)pszMsg;
}

/* -------------------------------------------------------------- audio ---- */

/* InfoNES hands us five raw 8-bit wave buffers per video frame (one per APU
 * channel) at its own rate. We mix them to mono int16 and resample to the
 * board's fixed 16 kHz I2S path. */
static unsigned int s_resample_acc;

void InfoNES_SoundInit(void) {}
int InfoNES_SoundOpen(int samples_per_sync, int sample_rate)
{
    (void)samples_per_sync;
    (void)sample_rate;
    s_resample_acc = 0;
    return 0;
}
void InfoNES_SoundClose(void) {}

void InfoNES_SoundOutput(int samples, BYTE *wave1, BYTE *wave2, BYTE *wave3,
                         BYTE *wave4, BYTE *wave5)
{
    /* ApuSampleRate is InfoNES' own rate (22050 or 44100 depending on quality). */
    const unsigned int src_rate = (ApuSampleRate > 0) ? ApuSampleRate : 44100u;
    const unsigned int dst_rate = INFONES_OUT_RATE;
    if (!g_infones_audio_sink)
        return;

    for (int i = 0; i < samples; i++) {
        int mix = ((int)wave1[i] + (int)wave2[i] + (int)wave3[i] +
                   (int)wave4[i] + (int)wave5[i]) / 5 - 128;
        s_resample_acc += dst_rate;
        if (s_resample_acc >= src_rate) {
            s_resample_acc -= src_rate;
            g_infones_audio_sink((short)(mix * 180));
        }
    }
}
