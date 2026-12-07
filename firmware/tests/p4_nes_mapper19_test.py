"""Exercise N163 banking and IRQ through the real mapper implementation."""
import subprocess,tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
def test_mapper19_banks_irq_and_audio_ram_registers():
 source=r'''#include <cassert>
#include <cstdint>
#include <cstring>
typedef uint8_t BYTE; typedef uint16_t WORD;
struct { int byRomSize=8, byVRomSize=16; } NesHeader;
BYTE rom[131072], vrom[131072], ppu[32768], sram[8192], *ROM=rom, *VROM=vrom, *PPURAM=ppu, *SRAM=sram, *SRAMBANK, *ROMBANK0, *ROMBANK1, *ROMBANK2, *ROMBANK3, *PPUBANK[16];
#define ROMPAGE(n) (ROM+(n)*8192)
#define ROMLASTPAGE(n) (ROM+NesHeader.byRomSize*16384-((n)+1)*8192)
#define VROMPAGE(n) (VROM+(n)*1024)
#define VRAMPAGE(n) (PPURAM+8192+(n)*1024)
#define CRAMPAGE(n) (PPURAM+((n)&31)*1024)
#define STEP_PER_SCANLINE 113
int irq=0;
#define IRQ_REQ irq=1
void (*MapperInit)(); void (*MapperWrite)(WORD,BYTE); void (*MapperSram)(WORD,BYTE); void (*MapperApu)(WORD,BYTE); BYTE (*MapperReadApu)(WORD); void (*MapperVSync)(); void (*MapperHSync)(); void (*MapperPPU)(WORD); void (*MapperRenderScreen)(BYTE);
void Map0_Sram(WORD,BYTE){} void Map0_VSync(){} void Map0_PPU(WORD){} void Map0_RenderScreen(BYTE){} void InfoNES_SetupChr(){} void K6502_Set_Int_Wiring(int,int){}
#include "InfoNES_Mapper_019.cpp"
int main(){
 Map19_Init(); assert(ROMBANK3==ROMLASTPAGE(0));
 Map19_Write(0xe000,3); Map19_Write(0xe800,5); Map19_Write(0xf000,7);
 assert(ROMBANK0==ROMPAGE(3)&&ROMBANK1==ROMPAGE(5)&&ROMBANK2==ROMPAGE(7));
 Map19_Write(0x8000,9); assert(PPUBANK[0]==VROMPAGE(9));
 Map19_Write(0x8800,0xe1); assert(PPUBANK[1]==VRAMPAGE(1));
 Map19_Write(0xc000,0xe0); assert(PPUBANK[8]==VRAMPAGE(0));
 Map19_Write(0xf800,0x80); Map19_Apu(0x4800,0x35); assert(Map19_ReadApu(0x4800)==0); Map19_Write(0xf800,0); assert(Map19_ReadApu(0x4800)==0x35);
 Map19_Apu(0x5000,0x80); Map19_Apu(0x5800,0xff); Map19_HSync(); assert(!irq); Map19_HSync(); assert(irq);
 Map19_Apu(0x5800,0); assert((Map19_ReadApu(0x5800)&128)==0);
 NesHeader.byVRomSize=0; Map19_Write(0xe800,0xff); Map19_Write(0x8000,0xff);
 assert(PPUBANK[0]>=PPURAM && PPUBANK[0]+1024<=PPURAM+8192);
}'''
 with tempfile.TemporaryDirectory() as d:
  c=Path(d)/'test.cpp';exe=Path(d)/'test';c.write_text(source)
  subprocess.run(['c++','-std=c++17','-I',str(ROOT/'components'/'infones'/'mapper'),str(c),'-o',str(exe)],check=True)
  subprocess.run([str(exe)],check=True)
