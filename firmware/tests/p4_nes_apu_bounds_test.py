"""Prevent the NES APU register bank from indexing with full 0x4000 addresses."""
from pathlib import Path
import re
ROOT = Path(__file__).resolve().parents[1] / 'components' / 'infones'

def test_apu_literal_register_indices_fit_the_24_byte_bank():
    # The bank mirrors CPU addresses $4000-$4017 using offsets 0x00..0x17.
    for path in ROOT.rglob('*'):
        if path.suffix not in ('.cpp', '.h'): continue
        source = path.read_text(errors='replace')
        for match in re.finditer(r'\bAPU_Reg\s*\[\s*(0x[0-9a-fA-F]+|[0-9]+)\s*\]', source):
            # The declaration expresses the array size, not an access.
            if re.search(r'\bBYTE\s*$', source[max(0, match.start()-12):match.start()]): continue
            index = int(match.group(1), 0)
            assert index < 0x18, f'{path.name}: invalid APU register offset {index:#x}'

if __name__ == '__main__': test_apu_literal_register_indices_fit_the_24_byte_bank()

def test_apu_event_queue_is_bounded_on_register_writes():
    source = (ROOT / 'InfoNES_pAPU.cpp').read_text()
    block = source.split('#define APU_WRITEFUNC', 1)[1].split('APU_WRITEFUNC(C1a', 1)[0]
    assert 'cur_event >= APU_EVENT_MAX' in block
    assert block.index('cur_event >= APU_EVENT_MAX') < block.index('ApuEventQueue[cur_event]')

def test_apu_queue_allocation_failure_cannot_be_dereferenced():
    source=(ROOT/'InfoNES_pAPU.cpp').read_text()
    block=source.split('#define APU_WRITEFUNC',1)[1].split('APU_WRITEFUNC(C1a',1)[0]
    assert '!ApuEventQueue' in block
    assert block.index('!ApuEventQueue') < block.index('ApuEventQueue[cur_event]')
