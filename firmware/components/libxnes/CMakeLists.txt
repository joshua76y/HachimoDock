# libxnes (MIT, Copyright(c) Jianjun Jiang) vendored for the Hachimo P4 NES page.
# Core is pure C99 and allocates only through xnes_malloc/xnes_free/xnes_memcpy/
# xnes_memset macros. We redirect allocation to PSRAM so the emulator's ctx,
# PPU frame buffers and cartridge ROM never consume the 384 KiB internal-static
# budget enforced by the firmware budget gate.
idf_component_register(
    SRCS
        "xnes.c"
        "cpu.c"
        "dma.c"
        "ppu.c"
        "apu.c"
        "controller.c"
        "cartridge.c"
        "mapper/mapper0.c"
        "mapper/mapper1.c"
        "mapper/mapper2.c"
        "mapper/mapper3.c"
        "mapper/mapper4.c"
        "mapper/mapper7.c"
        "mapper/mapper15.c"
        "mapper/mapper66.c"
        "mapper/mapper79.c"
        "mapper/mapper87.c"
        "mapper/mapper113.c"
        "mapper/mapper140.c"
        "mapper/mapper177.c"
        "mapper/mapper225.c"
        "mapper/mapper241.c"
        "port/pet_nes_psram.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES heap
    LDFRAGMENTS "linker.lf"
)

# Route all libxnes heap traffic to PSRAM (external SPIRAM) with an internal-RAM
# fallback for the tiny early allocations in case PSRAM is not yet installed.
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    "xnes_malloc(size)=pet_nes_psram_malloc(size)"
    "xnes_free(ptr)=pet_nes_psram_free(ptr)"
    "xnes_malloc_hot(size)=pet_nes_hot_malloc(size)"
    "XNES_PROFILE=1"
)
# Force-inject the allocator prototypes so the macro-expanded calls in vendored
# sources always have a declaration in scope, without touching upstream files.
target_compile_options(${COMPONENT_LIB} PRIVATE
    "-include" "${CMAKE_CURRENT_SOURCE_DIR}/port/pet_nes_psram.h"
)
