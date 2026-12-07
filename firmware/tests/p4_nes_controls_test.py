"""NES controls must preserve simultaneous held keys and release independently."""
import subprocess,tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
def test_held_controls_and_independent_release():
    code=r'''#include <assert.h>
#include <stdatomic.h>
#include "pet_p4_nes_controls.h"
int main(void) {
 atomic_uint s=0;
 pet_nes_control_key(&s,0x80,1); assert(atomic_load(&s)==0x80);
 pet_nes_control_direction(&s,0x01); assert(atomic_load(&s)==0x81);
 pet_nes_control_key(&s,0x40,1); assert(atomic_load(&s)==0xc1);
 pet_nes_control_direction(&s,0x00); assert(atomic_load(&s)==0xc0);
 pet_nes_control_key(&s,0x80,0); assert(atomic_load(&s)==0x40);
 pet_nes_control_key(&s,0x40,0); assert(atomic_load(&s)==0);
 return 0;
}'''
    with tempfile.TemporaryDirectory() as d:
        c=Path(d)/'test.c';exe=Path(d)/'test';c.write_text(code)
        subprocess.run(['cc','-std=c11','-I',str(ROOT/'main'),str(c),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
if __name__=='__main__':test_held_controls_and_independent_release()

def test_device_routes_press_release_and_neutral_directly_to_game():
    src=(ROOT/'main'/'pet_p4_input.c').read_text().split('const bool nes_page =',1)[1].split('/* Game controls take priority',1)[0]
    for value in ('PET_P4_INPUT_GESTURE_DOWN','PET_P4_INPUT_GESTURE_UP','pet_p4_nes_update_key'):
        assert value in src
    all_src=(ROOT/'main'/'pet_p4_input.c').read_text()
    assert 'pet_p4_nes_set_direction((uint8_t)atomic_load(&g_game_joystick_mask))' in all_src
    assert 'pet_p4_joystick_game_mask(&joystick' in all_src

def test_diagonal_axes_hysteresis_and_legacy_single_direction():
    code=r'''#include <assert.h>
#include "pet_p4_input_core.h"
int main(void) {
 pet_p4_joystick_decoder_t d;
 pet_p4_joystick_decoder_init(&d,2048,2048,900,500,350,140);
 unsigned m=0;
 m=pet_p4_joystick_game_mask(&d,2048,2048,m); assert(m==0);
 m=pet_p4_joystick_game_mask(&d,3000,3000,m); assert(m==0x0a); /* left + up */
 m=pet_p4_joystick_game_mask(&d,2300,3000,m); assert(m==0x0a); /* X held by hysteresis */
 m=pet_p4_joystick_game_mask(&d,2100,3000,m); assert(m==0x08); /* X releases */
 m=pet_p4_joystick_game_mask(&d,1000,1000,m); assert(m==0x05); /* right + down */
 m=pet_p4_joystick_game_mask(&d,2048,2048,m); assert(m==0);
 m=pet_p4_joystick_game_mask(&d,1000,3000,m); assert(m==0x09); /* right + up */
 m=pet_p4_joystick_game_mask(&d,3000,1000,m); assert(m==0x06); /* left + down */
 m=pet_p4_joystick_game_mask(&d,2048,2048,m); assert(m==0);
 assert(pet_p4_joystick_decoder_update(&d,3000,3000,10)==PET_P4_JOYSTICK_LEFT);
 assert(d.direction==PET_P4_JOYSTICK_LEFT); /* pet UI stays single-axis */
 return 0;
}'''
    with tempfile.TemporaryDirectory() as d:
        c=Path(d)/'test.c';exe=Path(d)/'test';c.write_text(code)
        subprocess.run(['cc','-std=c11','-I',str(ROOT/'main'),str(c),str(ROOT/'main'/'pet_p4_input_core.c'),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
