# InfoNES (C++, free software) vendored for the Hachimo P4 NES page.
# Only the display/CPU/APU core and the mappers actually shipped are compiled;
# InfoNES_Mapper.cpp unit-builds each mapper it includes.
idf_component_register(
    SRCS
        "InfoNES.cpp"
        "InfoNES_Mapper.cpp"
        "K6502.cpp"
        "InfoNES_pAPU.cpp"
        "pet_infones_glue.cpp"
    INCLUDE_DIRS "."
    PRIV_REQUIRES heap
    LDFRAGMENTS "linker.lf"
)

# Mapper dispatch and platform glue are cold: optimise them for size to keep
# the OTA slot inside its headroom. K6502/InfoNES stay at the global -O2.
set_source_files_properties("InfoNES_Mapper.cpp" "pet_infones_glue.cpp" "InfoNES_pAPU.cpp"
    PROPERTIES COMPILE_OPTIONS "-Os")

# The hot core must not run from QSPI flash: ~30k K6502 steps and a full PPU
# scanline render per frame would spend most of their time on I-cache misses.
