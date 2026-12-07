/* A triple-buffer producer may reuse neither the published nor the read slot. */
#pragma once
static inline int pet_nes_frame_next(int latest, int reader) {
    for (int slot = 0; slot < 3; ++slot) {
        if (slot != latest && slot != reader) return slot;
    }
    return -1;
}
