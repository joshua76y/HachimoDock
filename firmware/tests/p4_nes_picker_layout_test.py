"""Regression contract for the redesigned P4 NES ROM picker UI and hit geometry."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1] / "main"
NES_H = (ROOT / "pet_p4_nes.h").read_text()
NES_C = (ROOT / "pet_p4_nes.c").read_text()
RENDERER_C = (ROOT / "pet_p4_renderer.c").read_text()
INPUT_C = (ROOT / "pet_p4_input.c").read_text()
TOUCH_C = (ROOT / "pet_p4_touch.c").read_text()


def _define_int(src: str, name: str) -> int:
    m = re.search(rf"#define\s+{re.escape(name)}\s+(\d+)U?", src)
    assert m, f"Missing #define {name}"
    return int(m.group(1))


def test_picker_geometry_has_zero_overlap_inside_640x480():
    page_size = _define_int(NES_H, "PET_NES_PICKER_PAGE_SIZE")
    list_x = _define_int(NES_H, "PET_NES_PICKER_LIST_X")
    list_y = _define_int(NES_H, "PET_NES_PICKER_LIST_Y")
    card_w = _define_int(NES_H, "PET_NES_PICKER_CARD_W")
    card_h = _define_int(NES_H, "PET_NES_PICKER_CARD_H")
    step_y = _define_int(NES_H, "PET_NES_PICKER_CARD_STEP_Y")
    pill_x = _define_int(NES_H, "PET_NES_PICKER_PAGE_PILL_X")
    pill_y = _define_int(NES_H, "PET_NES_PICKER_PAGE_PILL_Y")
    pill_w = _define_int(NES_H, "PET_NES_PICKER_PAGE_PILL_W")
    pill_h = _define_int(NES_H, "PET_NES_PICKER_PAGE_PILL_H")

    assert page_size == 6
    assert 0 < list_x and list_x + card_w <= 640
    assert step_y > card_h, "Adjacent cards must have positive vertical gap"
    header_bottom = 12 + 58
    assert list_y > header_bottom, "First card must sit cleanly below header"
    last_card_bottom = list_y + (page_size - 1) * step_y + card_h
    assert last_card_bottom <= 400, f"Last card bottom {last_card_bottom} overlaps status strip"
    # Header pills: count pill is x=402..506, page pill is x=516..612
    assert pill_x >= 506 + 8, "Count pill and page pill must not overlap"
    assert pill_x + pill_w <= 624
    assert pill_y >= 12 and pill_y + pill_h <= header_bottom


def test_renderer_owns_antialiased_nes_picker_with_utf8_titles():
    assert "static void render_nes_picker_page(void)" in RENDERER_C
    assert "if (pet_p4_nes_picker_active()) {\n    render_nes_picker_page();" in RENDERER_C
    assert 'draw_text_line_vcenter("NES 游戏库"' in RENDERER_C
    assert "draw_text_line_medium_vcenter(" in RENDERER_C
    assert "nes_format_rom_title(" in RENDERER_C
    assert "nes_format_rom_size(" in RENDERER_C
    # Dedicated error strip between list and footer (y=404..430)
    assert "fill_round_rect_outline(16, 404, 608, 26" in RENDERER_C
    assert "fill_round_rect_outline(16, 436, 608, 32" in RENDERER_C


def test_rom_names_are_preserved_and_sorted():
    assert "char name[96];" in NES_H
    assert "qsort(table, count, sizeof(pet_nes_rom_entry_t), compare_rom_entry);" in NES_C
    assert "pet_p4_nes_picker_select" in NES_C
    assert "pet_p4_nes_picker_hit" in NES_C


def test_picker_supports_k_button_confirm_and_touch_without_leaking_in_gameplay():
    assert '"button.k.short_press"' in INPUT_C.split("if (pet_p4_nes_picker_active())", 1)[1].split("return true;\n  }", 1)[0]
    nes_touch = TOUCH_C.split('strcmp(state->screen_page, "nes") == 0', 1)[1].split("continue;", 1)[0]
    assert "pet_p4_nes_picker_active()" in nes_touch
    assert "pet_p4_nes_picker_hit(" in nes_touch
    assert "PET_P4_TOUCH_SWIPE_LEFT" in nes_touch
    assert "PET_P4_TOUCH_SWIPE_RIGHT" in nes_touch


if __name__ == "__main__":
    test_picker_geometry_has_zero_overlap_inside_640x480()
    test_renderer_owns_antialiased_nes_picker_with_utf8_titles()
    test_rom_names_are_preserved_and_sorted()
    test_picker_supports_k_button_confirm_and_touch_without_leaking_in_gameplay()
    print("OK")
