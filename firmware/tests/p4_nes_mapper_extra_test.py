"""Exercise MMC4 and JF-11 banking through the real mapper implementation."""
import subprocess,tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
def test_mapper10_and_140_banks_and_latches():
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
int mirroring=-1; void InfoNES_Mirroring(int v){mirroring=v;}
void Map0_Init(); void Map0_Write(WORD,BYTE){} void Map0_Sram(WORD,BYTE){} void Map0_Apu(WORD,BYTE){} BYTE Map0_ReadApu(WORD){return 0;} void Map0_HSync(){} void Map0_VSync(){} void Map0_PPU(WORD){} void Map0_RenderScreen(BYTE){} void InfoNES_SetupChr(){} void K6502_Set_Int_Wiring(int,int){}
void Map0_Init(){ MapperSram=Map0_Sram; MapperApu=Map0_Apu; MapperReadApu=Map0_ReadApu; MapperWrite=Map0_Write; MapperVSync=Map0_VSync; MapperHSync=Map0_HSync; MapperPPU=Map0_PPU; MapperRenderScreen=Map0_RenderScreen; }
#include "InfoNES_Mapper_010.cpp"
#include "InfoNES_Mapper_140.cpp"
int main(){
 Map10_Init(); assert(ROMBANK2==ROMLASTPAGE(1));
 Map10_Write(0xa000,3); assert(ROMBANK0==ROMPAGE(6)&&ROMBANK1==ROMPAGE(7));
 Map10_Write(0xb000,2); Map10_Write(0xc000,4);
 Map10_PPU(0x0fd8); assert(PPUBANK[0]==VROMPAGE(8));
 Map10_PPU(0x0fe8); assert(PPUBANK[0]==VROMPAGE(16));
 Map10_Write(0xf000,1); assert(mirroring==0);
 Map140_Init(); Map140_Sram(0x6000,0x21);
 assert(ROMBANK0==ROMPAGE(8)&&PPUBANK[0]==VROMPAGE(8));
}
'''
 with tempfile.TemporaryDirectory() as d:
  c=Path(d)/'test.cpp';exe=Path(d)/'test';c.write_text(source)
  subprocess.run(['c++','-std=c++17','-I',str(ROOT/'components'/'infones'/'mapper'),str(c),'-o',str(exe)],check=True)
  subprocess.run([str(exe)],check=True)
