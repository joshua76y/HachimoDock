/* Shared controller bitset: high nibble is buttons, low nibble is D-pad. */
#pragma once
#include <stdbool.h>
#include <stdatomic.h>
static inline void pet_nes_control_key(atomic_uint *state, unsigned mask, bool down) {
    if (down) atomic_fetch_or(state, mask & 0xf0u);
    else atomic_fetch_and(state, ~(mask & 0xf0u));
}
static inline void pet_nes_control_direction(atomic_uint *state, unsigned direction) {
    unsigned old = atomic_load(state), next;
    do { next = (old & 0xf0u) | (direction & 0x0fu); }
    while (!atomic_compare_exchange_weak(state, &old, next));
}
