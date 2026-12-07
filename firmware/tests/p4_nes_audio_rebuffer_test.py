"""A starved NES stream must rebuild its safety buffer without changing voice."""
from pathlib import Path
import subprocess,tempfile
ROOT=Path(__file__).resolve().parents[1]
def test_only_empty_live_nes_stream_rebuffers():
 code=r'''#include <assert.h>
#include "pet_p4_audio_nes_rebuffer.h"
int main(void){
 assert(pet_nes_audio_needs_rebuffer("nes-page",0,0));
 assert(!pet_nes_audio_needs_rebuffer("nes-page",20,0));
 assert(!pet_nes_audio_needs_rebuffer("nes-page",0,1));
 assert(!pet_nes_audio_needs_rebuffer("voice",0,0));
 assert(!pet_nes_audio_needs_rebuffer(0,0,0));
}'''
 with tempfile.TemporaryDirectory() as d:
  p=Path(d)/'t.c';b=Path(d)/'t';p.write_text(code)
  subprocess.run(['cc','-std=c11','-I',str(ROOT/'main'),str(p),'-o',str(b)],check=True)
  subprocess.run([str(b)],check=True)

def test_game_audio_drain_is_nonblocking_and_catches_up():
 src=(ROOT/'main'/'pet_p4_nes.c').read_text().split('static void __attribute__((optimize("O2"))) nes_step_frame(void)',1)[1].split('static void nes_perf_log(void)',1)[0]
 assert 'pet_p4_audio_stream_nes_owned()' in src
 assert 'PET_P4_AUDIO_MATCH_BUSY' not in src
 assert 'pet_nes_audio_drain_count(avail,' in src
 assert 'pet_p4_audio_stream_matches("nes-page")' not in src
 code=r'''#include <assert.h>
#include "pet_p4_audio_nes_rebuffer.h"
int main(void){ assert(pet_nes_audio_drain_count(0,320)==0); assert(pet_nes_audio_drain_count(267,320)==267); assert(pet_nes_audio_drain_count(534,320)==320); }'''
 with tempfile.TemporaryDirectory() as d:
  p=Path(d)/'t.c';b=Path(d)/'t';p.write_text(code)
  subprocess.run(['cc','-std=c11','-I',str(ROOT/'main'),str(p),'-o',str(b)],check=True)
  subprocess.run([str(b)],check=True)
