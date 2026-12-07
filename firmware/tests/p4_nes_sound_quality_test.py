"""NES mixer must produce silence and prevent old channel samples leaking."""
import subprocess, tempfile
from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]

def test_mixer_silence_dc_removal_and_resampling():
    source = r'''#include <assert.h>
#include <stdlib.h>
#include "pet_infones_mix.h"
int main(void) {
 pet_nes_mixer m = {0}; short out=123; int emitted=0;
 for (int i=0;i<22020;i++) if (pet_nes_mix_sample(&m,22020,0,0,0,0,0,&out)) { assert(out==0); emitted++; }
 assert(emitted==16000);
 for (int i=0;i<22020;i++) pet_nes_mix_sample(&m,22020,10,10,10,10,20,&out);
 assert(abs(out)<4);
 int peak=0;
 for (int i=0;i<22020;i++) if(pet_nes_mix_sample(&m,22020,(i/20)%2?15:0,0,0,0,0,&out)) { if(abs(out)>peak)peak=abs(out); }
 assert(peak>20 && peak<32767);
 m = (pet_nes_mixer){0}; peak=0;
 for (int i=0;i<22020;i++) if(pet_nes_mix_sample(&m,22020,(i/30)%2?255:0,(i/30)%2?255:0,(i/30)%2?255:0,(i/30)%2?15:0,(i/30)%2?127:0,&out)) { if(abs(out)>peak)peak=abs(out); }
 assert(peak>10000 && peak<32767);
 return 0;
}'''
    with tempfile.TemporaryDirectory() as d:
        c=Path(d)/'test.c'; exe=Path(d)/'test'; c.write_text(source)
        subprocess.run(['cc','-std=c11','-I',str(ROOT/'components'/'infones'),str(c),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)

def test_channels_overwrite_every_sample():
    src=(ROOT/'components'/'infones'/'InfoNES_pAPU.cpp').read_text()
    for ch in range(3):
        assert f'wave_buffers[{ch}][i] = 0;\n      continue;' in src
    assert 'wave_buffers[4][i] = 0;' in src

def test_blue_green_buttons_swapped_for_game():
    src=(ROOT/'main'/'pet_p4_input.c').read_text().split('const bool nes_page =',1)[1].split('/* Game controls take priority',1)[0]
    assert 'PET_P4_INPUT_CONTROL_KEY3: key = PET_NES_BTN_B' in src
    assert 'PET_P4_INPUT_CONTROL_KEY4: key = PET_NES_BTN_A' in src

def test_envelope_and_sweep_timers_use_signed_sample_scaled_counters():
    src=(ROOT/'components'/'infones'/'InfoNES_pAPU.cpp').read_text()
    for name in ('ApuC1EnvPhase','ApuC2EnvPhase','ApuC4EnvPhase','ApuC1SweepPhase','ApuC2SweepPhase'):
        assert f'int {name};' in src
    for name in ('ApuC1EnvDelay','ApuC2EnvDelay','ApuC4EnvDelay','ApuC1SweepDelay','ApuC2SweepDelay'):
        assert f'{name} * (int)ApuSamplesPerSync' in src

def test_noise_constant_volume_flag_matches_pulse_channels():
    src=(ROOT/'components'/'infones'/'InfoNES_pAPU.cpp').read_text().split('void ApuRenderingWave4(void)',1)[1].split('void ApuRenderingWave5(void)',1)[0]
    assert 'if ( ApuC4Env )' in src
    assert 'if ( !ApuC4Env )' not in src
