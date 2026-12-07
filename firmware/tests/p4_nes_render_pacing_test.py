"""NES display pacing must allow the board to present up to 60 Hz."""
from pathlib import Path

def test_nes_page_has_its_own_60hz_presentation_interval():
    src=(Path(__file__).resolve().parents[1]/'main'/'pet_p4_main.c').read_text()
    assert '#define PET_P4_NES_RENDER_INTERVAL_MS 16ULL' in src
    render=src.split('now_ms - last_render_ms >=',1)[1].split('memcpy(g_render_state',1)[0]
    assert 'PET_P4_NES_RENDER_INTERVAL_MS' in render and '"nes"' in render
if __name__=='__main__':test_nes_page_has_its_own_60hz_presentation_interval()
