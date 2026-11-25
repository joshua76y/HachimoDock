/* PSRAM-backed allocator shim for vendored libxnes.
 * Keeps all emulator heap traffic off the 384 KiB internal-static budget. */
#include "pet_nes_psram.h"
#include "esp_heap_caps.h"

void *pet_nes_psram_malloc(size_t size)
{
    void *p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) {
        /* Early-boot fallback: PSRAM may not be installed yet. */
        p = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    return p;
}

void pet_nes_psram_free(void *ptr)
{
    if (ptr) heap_caps_free(ptr);
}
