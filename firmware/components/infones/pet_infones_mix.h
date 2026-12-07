/* NES channel mixing and DC removal for the 16 kHz board speaker. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    unsigned phase;
    unsigned count;
    int32_t sum;
    int32_t previous;
    int32_t highpass;
    bool initialized;
} pet_nes_mixer;

static inline bool pet_nes_mix_sample(pet_nes_mixer *m, unsigned rate,
                                     unsigned p1, unsigned p2, unsigned triangle,
                                     unsigned noise, unsigned dmc, short *output) {
    /* InfoNES pulse and triangle buffers span 0..255, noise 0..15 and
     * DMC 0..127. Normalize before mixing to avoid clipping. */
    m->sum += (int32_t)(((p1 + p2) * 3u + triangle * 3u) / 17u + noise * 2u + dmc / 2u) * 90;
    m->count++;
    m->phase += 16000u;
    if (m->phase < rate) return false;
    m->phase -= rate;
    int32_t sample = m->sum / (int32_t)m->count;
    m->sum = 0;
    m->count = 0;
    if (!m->initialized) { m->previous = sample; m->initialized = true; }
    m->highpass = sample - m->previous + (m->highpass * 255) / 256;
    m->previous = sample;
    if (m->highpass > 32767) m->highpass = 32767;
    if (m->highpass < -32768) m->highpass = -32768;
    *output = (short)m->highpass;
    return true;
}
