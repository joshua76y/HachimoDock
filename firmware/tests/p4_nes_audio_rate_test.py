"""The 22.05 kHz NES path must produce 16 kHz without accumulating drift."""
import subprocess,tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
def test_resampling_matches_output_rate_for_both_nes_quality_modes():
    source=r'''#include <assert.h>
#include "pet_infones_resample.h"
static void check(unsigned per_frame) {
 unsigned phase=0, count=0, rate=per_frame*60;
 for (unsigned i=0;i<per_frame*600;i++) count+=pet_infones_resample_tick(&phase,rate);
 assert(count==160000);
}
int main(void) { check(367); check(735); return 0; }
'''
    with tempfile.TemporaryDirectory() as d:
        c=Path(d)/'test.c';exe=Path(d)/'test';c.write_text(source)
        subprocess.run(['cc','-std=c11','-I',str(ROOT/'components'/'infones'),str(c),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
if __name__=='__main__':test_resampling_matches_output_rate_for_both_nes_quality_modes()
