#ifndef PET_NES_PSRAM_H
#define PET_NES_PSRAM_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void *pet_nes_psram_malloc(size_t size);
void pet_nes_psram_free(void *ptr);

/* Hot blocks (CHR pattern tables): prefer internal RAM, PSRAM as fallback. */
void *pet_nes_hot_malloc(size_t size);

#ifdef __cplusplus
}
#endif

#endif /* PET_NES_PSRAM_H */
