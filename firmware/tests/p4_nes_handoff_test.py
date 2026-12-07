"""A producer must never overwrite the published or currently-read frame."""
import subprocess
import tempfile
from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]

def test_frame_slot_selection_never_overwrites_visible_buffers():
    code = r'''#include <assert.h>
#include "pet_p4_nes_frame.h"
int main(void) {
  for (int latest = -1; latest < 3; ++latest)
    for (int reader = -1; reader < 3; ++reader) {
      int next = pet_nes_frame_next(latest, reader);
      assert(next >= 0 && next < 3);
      assert(next != latest && next != reader);
    }
  return 0;
}'''
    with tempfile.TemporaryDirectory() as d:
        c=Path(d)/'test.c';exe=Path(d)/'test';c.write_text(code)
        subprocess.run(['cc','-std=c11','-I',str(ROOT/'main'),str(c),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
if __name__ == '__main__':test_frame_slot_selection_never_overwrites_visible_buffers()
