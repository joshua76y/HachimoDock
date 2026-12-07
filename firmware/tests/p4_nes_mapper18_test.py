"""Jaleco SS88006 banking, RAM protection and interrupt behavior."""
import subprocess,tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
def test_mapper18_banks_ram_and_irq():
 source=r'''#include <cassert>
#include <cstdint>
#include <cstring>
typedef uint8_t BYTE; typedef uint16_t WORD;
struct { int byRomSize=8, byVRomSize=16; } NesHeader;
BYTE MapperNo=23;
BYTE rom[131072], vrom[131072], ppu[32768], sram[8192], *ROM=rom, *VROM=vrom, *PPURAM=ppu, *SRAM=sram, *SRAMBANK, *ROMBANK0, *ROMBANK1, *ROMBANK2, *ROMBANK3, *PPUBANK[16];
#define ROMPAGE(n) (ROM+(n)*8192)
#define ROMLASTPAGE(n) (ROM+NesHeader.byRomSize*16384-((n)+1)*8192)
#define VROMPAGE(n) (VROM+(n)*1024)
#define CRAMPAGE(n) (PPURAM+((n)&31)*1024)
#define STEP_PER_SCANLINE 113
int irq=0,mirror=-1;
#define IRQ_REQ irq=1
void (*MapperInit)(); void (*MapperWrite)(WORD,BYTE); void (*MapperSram)(WORD,BYTE); void (*MapperApu)(WORD,BYTE); BYTE (*MapperReadApu)(WORD); void (*MapperVSync)(); void (*MapperHSync)(); void (*MapperPPU)(WORD); void (*MapperRenderScreen)(BYTE);
void Map0_Sram(WORD,BYTE){} void Map0_Apu(WORD,BYTE){} BYTE Map0_ReadApu(WORD){return 0;} void Map0_VSync(){} void Map0_PPU(WORD){} void Map0_RenderScreen(BYTE){} void InfoNES_SetupChr(){} void K6502_Set_Int_Wiring(int,int){} void InfoNES_Mirroring(int m){mirror=m;}
#include "InfoNES_Mapper_018.cpp"
int main(){
 Map18_Init(); Map18_Write(0x8000,3); Map18_Write(0x8001,1);
 assert(ROMBANK0==ROMPAGE(19 % 16));
 Map18_Write(0xa002,4); Map18_Write(0xa003,1); assert(PPUBANK[1]==VROMPAGE(20));
 Map18_Write(0x9002,0); assert(!Map18_CanRead() && !Map18_CanWrite());
 Map18_Write(0x9002,1); assert(Map18_CanRead() && !Map18_CanWrite());
 Map18_Write(0x9002,3); assert(Map18_CanRead() && Map18_CanWrite());
 Map18_Write(0xe000,1); Map18_Write(0xf000,0); Map18_Write(0xf001,1); Map18_HSync(); assert(irq);
 Map18_Write(0xf002,2); assert(mirror==3);
}
'''
 with tempfile.TemporaryDirectory() as d:
  c=Path(d)/'t.cpp';exe=Path(d)/'t';c.write_text(source)
  subprocess.run(['c++','-std=c++17','-I',str(ROOT/'components'/'infones'/'mapper'),str(c),'-o',str(exe)],check=True)
  subprocess.run([str(exe)],check=True)

def test_mapper18_sram_protection_is_applied_to_cpu_bus():
 src=(ROOT/'components'/'infones'/'K6502_rw.h').read_text()
 assert 'MapperNo == 18 && !Map18_CanRead()' in src
 assert 'MapperNo == 18 && !Map18_CanWrite()' in src
