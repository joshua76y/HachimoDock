"""Keep long ROM paths and expose cartridge load failures in the picker."""
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
def test_long_fat_filename_is_not_silently_truncated():
    header=(ROOT/'main'/'pet_p4_nes.h').read_text()
    source=(ROOT/'main'/'pet_p4_nes.c').read_text()
    assert 'char path[288]' in header
    assert 'char full[288]' in source
    assert 'sizeof(table[count].path)' in source

def test_mapper_failure_is_visible_in_rom_picker():
    glue=(ROOT/'components'/'infones'/'pet_infones_glue.cpp').read_text()
    source=(ROOT/'main'/'pet_p4_nes.c').read_text()
    assert 'pet_infones_failed_mapper' in glue
    assert 'MAPPER %d UNSUPPORTED' in source
    assert 's_last_error[0]' in source.split('/* Single column, NES_PICKER_PAGE_SIZE',1)[1].split('return true;',1)[0]
