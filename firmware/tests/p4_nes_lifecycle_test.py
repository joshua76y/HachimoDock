"""P4 NES must release its scan table and stop stepping when it exits."""
from pathlib import Path
import re

SOURCE = (Path(__file__).resolve().parents[1] / 'main' / 'pet_p4_nes.c').read_text()

def body(name):
    m = re.search(r'\b' + re.escape(name) + r'\s*\([^;]*?\)\s*\{', SOURCE, re.S)
    assert m, name
    start = m.end(); depth = 1
    for i in range(start, len(SOURCE)):
        depth += (SOURCE[i] == '{') - (SOURCE[i] == '}')
        if not depth: return SOURCE[start:i]
    raise AssertionError(name)

def test_scanning_releases_the_previous_rom_table():
    source = body('pet_p4_nes_scan_roms')
    assert 'heap_caps_free(s_roms->entries)' in source
    assert source.index('heap_caps_free(s_roms->entries)') < source.index('heap_caps_free(s_roms)')

def test_exit_disables_the_emulation_task_mode():
    source = body('pet_p4_nes_close')
    assert re.search(r's_mode\s*=\s*NES_MODE_IDLE', source)

def test_failed_rom_open_cannot_continue_using_released_core():
    source = body('pet_p4_nes_open')
    assert source.index('s_mode = NES_MODE_PICKER') < source.index('pet_infones_load(rom->path)')

if __name__ == '__main__':
    test_scanning_releases_the_previous_rom_table(); test_exit_disables_the_emulation_task_mode(); test_failed_rom_open_cannot_continue_using_released_core()

def test_rom_picker_retries_failed_tf_mount_without_formatting():
    source = body('pet_p4_nes_scan_roms')
    assert 'pet_p4_sd_retry' in source
    assert 'reformat' not in source and 'f_mkfs' not in source

def test_emulation_task_sleeps_in_picker_and_wakes_when_game_starts():
    task = body('nes_emulation_task')
    opened = body('pet_p4_nes_open')
    assert 'ulTaskNotifyTake(pdTRUE, portMAX_DELAY)' in task
    assert 'xTaskNotifyGive(s_emu_task)' in opened

def test_exit_returns_nes_core_memory_to_the_system():
    close = body('pet_p4_nes_close')
    assert 'pet_infones_deinit()' in close
    assert 's_core_ready = false' in close

def test_game_mode_suspends_appearance_preparation():
    main=(Path(__file__).resolve().parents[1] / 'main' / 'pet_p4_main.c').read_text()
    call=main.rsplit('pet_p4_renderer_set_asset_preparation_suspended(',1)[1].split(');',1)[0]
    assert 'screen_page' in call and '"nes"' in call
