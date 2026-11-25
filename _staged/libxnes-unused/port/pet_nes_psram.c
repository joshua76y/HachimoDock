/* Allocator shim for the vendored libxnes.
 *
 * The emulator used to send *every* allocation to PSRAM to stay inside the
 * internal-static budget. That was a performance mistake: the CPU/PPU/APU
 * state and the CHR pattern tables are touched millions of times per frame,
 * so keeping them behind the external-memory cache dominated frame time.
 *
 * Policy:
 *   - small blocks (<= 32 KiB: context struct, CHR ROM, PRG RAM, palette) are
 *     placed in internal RAM when there is headroom, because they are hot;
 *   - large blocks (pixel planes, PRG ROM images) go to PSRAM, where their
 *     sequential access pattern is cheap;
 *   - a reserve is kept in internal RAM so Wi-Fi/audio/UI allocation never
 *     fails because the emulator grabbed the last free kilobyte.
 */
#include "pet_nes_psram.h"
#include "esp_heap_caps.h"

#define PET_NES_SMALL_BLOCK       (32u * 1024u)
#define PET_NES_INTERNAL_RESERVE  (72u * 1024u)

void *pet_nes_psram_malloc(size_t size)
{
    if (size > 0 && size <= PET_NES_SMALL_BLOCK) {
        size_t free_internal =
            heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (free_internal > size + PET_NES_INTERNAL_RESERVE) {
            void *fast = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            if (fast) return fast;
        }
    }

    void *p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) {
        /* Last resort (PSRAM absent or exhausted): internal RAM anyway. */
        p = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    return p;
}

/* CHR pattern tables are read at random offsets for every background and
 * sprite pixel, so a PSRAM cache miss there dominates frame time. Give them
 * priority on internal RAM while still keeping a small cushion free. */
void *pet_nes_hot_malloc(size_t size)
{
    size_t free_internal =
        heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (size > 0 && free_internal > size + (8u * 1024u)) {
        void *fast = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (fast) return fast;
    }
    return pet_nes_psram_malloc(size);
}

void pet_nes_psram_free(void *ptr)
{
    if (ptr) heap_caps_free(ptr);
}
