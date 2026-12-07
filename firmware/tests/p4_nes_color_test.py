"""NES frame colours must map RGB555 pixels to the display's RGB565 format."""
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

def test_nes_rgb555_to_display_rgb565():
    source = r'''#include <assert.h>
#include "pet_p4_nes_color.h"
int main(void) {
  assert(pet_nes_rgb555_to_rgb565(0x0000) == 0x0000);
  assert(pet_nes_rgb555_to_rgb565(0x7c00) == 0xf800);
  assert(pet_nes_rgb555_to_rgb565(0x03e0) == 0x07e0);
  assert(pet_nes_rgb555_to_rgb565(0x001f) == 0x001f);
  assert(pet_nes_rgb555_to_rgb565(0x7fff) == 0xffff);
  assert(pet_nes_rgb555_to_rgb565(0xffff) == 0xffff);
  return 0;
}'''
    with tempfile.TemporaryDirectory() as d:
        c = Path(d) / 'test.c'; exe = Path(d) / 'test'
        c.write_text(source)
        subprocess.run(['cc', '-std=c11', '-I', str(ROOT / 'main'), str(c), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True)

if __name__ == '__main__':
    test_nes_rgb555_to_display_rgb565()
