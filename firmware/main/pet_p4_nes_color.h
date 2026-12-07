/* InfoNES stores a 15-bit RGB555 colour and uses bit 15 for priority; the
 * panel consumes RGB565. Expand the green channel when publishing a frame. */
#pragma once
#include <stdint.h>
static inline uint16_t pet_nes_rgb555_to_rgb565(uint16_t pixel) {
    uint16_t green = (pixel >> 5) & 0x1fu;
    return (uint16_t)(((pixel & 0x7c00u) << 1) | (green << 6)
        | ((green >> 4) << 5) | (pixel & 0x1fu));
}
