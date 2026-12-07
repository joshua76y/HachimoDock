/* Nintendo MMC4: 16K PRG and two independently latched 4K CHR banks.
 * Hardware description: https://www.nesdev.org/wiki/MMC4 */
static BYTE map10_banks[4], map10_latch[2];
static void map10_update(unsigned side) {
  if (!NesHeader.byVRomSize) return;
  unsigned bank = map10_banks[side * 2 + map10_latch[side]];
  unsigned pages = (unsigned)NesHeader.byVRomSize * 8;
  for (unsigned i = 0; i < 4; ++i)
    PPUBANK[side * 4 + i] = VROMPAGE((bank * 4 + i) % pages);
  InfoNES_SetupChr();
}
void Map10_Write(WORD addr, BYTE data) {
  switch (addr & 0xf000) {
    case 0xa000: {
      unsigned page = ((data & 15) % NesHeader.byRomSize) * 2;
      ROMBANK0 = ROMPAGE(page); ROMBANK1 = ROMPAGE(page + 1); break;
    }
    case 0xb000: case 0xc000: case 0xd000: case 0xe000: {
      unsigned reg = (addr >> 12) - 0xb;
      map10_banks[reg] = data & 31;
      if (map10_latch[reg / 2] == (reg & 1)) map10_update(reg / 2);
      break;
    }
    case 0xf000: InfoNES_Mirroring((data & 1) ? 0 : 1); break;
  }
}
void Map10_PPU(WORD addr) {
  unsigned side = (addr >> 12) & 1, latch;
  switch (addr & 0x0ff8) {
    case 0x0fd8: latch = 0; break;
    case 0x0fe8: latch = 1; break;
    default: return;
  }
  if (map10_latch[side] != latch) { map10_latch[side] = latch; map10_update(side); }
}
void Map10_Init() {
  MapperInit = Map10_Init; MapperWrite = Map10_Write; MapperSram = Map0_Sram;
  MapperApu = Map0_Apu; MapperReadApu = Map0_ReadApu;
  MapperVSync = Map0_VSync; MapperHSync = Map0_HSync;
  MapperPPU = Map10_PPU; MapperRenderScreen = Map0_RenderScreen;
  SRAMBANK = SRAM; ROMBANK0 = ROMPAGE(0); ROMBANK1 = ROMPAGE(1);
  ROMBANK2 = ROMLASTPAGE(1); ROMBANK3 = ROMLASTPAGE(0);
  memset(map10_banks, 0, sizeof(map10_banks)); map10_latch[0] = map10_latch[1] = 1;
  map10_update(0); map10_update(1); K6502_Set_Int_Wiring(1, 1);
}
