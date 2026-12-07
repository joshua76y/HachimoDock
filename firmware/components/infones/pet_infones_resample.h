/* Integer phase accumulator for the 16 kHz board audio stream. */
#pragma once
#include <stdbool.h>
static inline bool pet_infones_resample_tick(unsigned *phase, unsigned source_rate) {
    *phase += 16000u;
    if (*phase < source_rate) return false;
    *phase -= source_rate;
    return true;
}
