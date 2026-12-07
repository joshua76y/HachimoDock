"""VRC4 address variants, banks and interrupt register behavior."""
import subprocess,tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
def test_vrc4_register_variants_banks_and_irq():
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
#include "InfoNES_Mapper_023.cpp"
int main(){
 MapperNo=23; Map23_Init(); Map23_Write(0x8000,3); assert(ROMBANK0==ROMPAGE(3));
 Map23_Write(0x9002,2); assert(ROMBANK2==ROMPAGE(3)&&ROMBANK0==ROMLASTPAGE(1));
 Map23_Write(0xb000,3); Map23_Write(0xb001,2); assert(PPUBANK[0]==VROMPAGE(35));
 Map23_Write(0xc008,4); Map23_Write(0xc00c,1); assert(PPUBANK[3]==VROMPAGE(20));
 Map23_Write(0x9000,1); assert(mirror==0);
 Map23_Write(0xf000,15); Map23_Write(0xf001,15); Map23_Write(0xf002,2); Map23_HSync(); assert(!irq); Map23_HSync(); assert(irq);
 MapperNo=25; Map25_Init(); Map25_Write(0xb000,5); Map25_Write(0xb002,1); assert(PPUBANK[0]==VROMPAGE(21));
 Map25_Write(0xb004,6); Map25_Write(0xb00c,1); assert(PPUBANK[1]==VROMPAGE(22));
}'''
 with tempfile.TemporaryDirectory() as d:
  c=Path(d)/'t.cpp';exe=Path(d)/'t';c.write_text(source)
  subprocess.run(['c++','-std=c++17','-I',str(ROOT/'components'/'infones'/'mapper'),str(c),'-o',str(exe)],check=True)
  subprocess.run([str(exe)],check=True)
