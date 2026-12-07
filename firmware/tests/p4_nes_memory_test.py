"""Idle TF speed tests must not permanently occupy RAM needed by the emulator."""
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]

def test_tf_raw_probe_uses_transient_dma_memory():
    src=(ROOT/'main'/'pet_p4_sd.c').read_text().split('static uint32_t probe_raw_read_kbps(void)',1)[1].split('static bool mount_card(void)',1)[0]
    assert 'static uint8_t buf[' not in src
    assert 'MALLOC_CAP_DMA' in src and 'heap_caps_free(buf)' in src

def test_nes_hot_pattern_memory_prefers_internal_ram():
    src=(ROOT/'components'/'infones'/'InfoNES.cpp').read_text().split('if ( !ChrBuf )',1)[1].split('if ( !PPURAM )',1)[0]
    assert 'MALLOC_CAP_INTERNAL' in src and 'MALLOC_CAP_SPIRAM' in src

def test_nes_core_checks_each_required_buffer_before_clearing():
    src=(ROOT/'components'/'infones'/'InfoNES.cpp').read_text().split('void InfoNES_Init()',1)[1].split('void InfoNES_Fin()',1)[0]
    for name in ('WorkFrame','ChrBuf','PPURAM','SRAM'):
        assert f'if ( !{name} ) return;' in src

def test_tf_export_allocates_internal_dma_buffer_before_opening_destination():
    src=(ROOT/'main'/'pet_p4_raw_assets.c').read_text().split('bool pet_p4_raw_assets_export_to_tf(',1)[1].split('bool pet_p4_raw_assets_tf_write_begin(',1)[0]
    assert 'static unsigned char chunk[' not in src
    allocator=(ROOT/'main'/'pet_p4_raw_assets.c').read_text().split('tf_dma_buffer_alloc(',1)[1].split('/* Copy a flash',1)[0]
    assert 'MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA' in allocator
    assert src.index('tf_dma_buffer_alloc') < src.index('fopen(path, "wb")')
    assert 'heap_caps_free(chunk)' in src

def test_reset_clears_all_ppu_ram_not_the_pointer_size():
    src=(ROOT/'components'/'infones'/'InfoNES.cpp').read_text().split('void InfoNES_SetupPPU()',1)[1].split('void InfoNES_Mirroring(',1)[0]
    assert 'InfoNES_MemorySet( PPURAM, 0, PPURAM_SIZE )' in src
    assert 'sizeof PPURAM' not in src
