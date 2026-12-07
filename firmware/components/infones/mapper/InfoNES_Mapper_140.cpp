/* Jaleco JF-11/JF-14: 32K PRG and 8K CHR register at $6000-$7fff.
 * https://www.nesdev.org/wiki/INES_Mapper_066 */
void Map140_Sram(WORD addr, BYTE data) {
  (void)addr;
  unsigned prg_pages = (unsigned)NesHeader.byRomSize * 2;
  unsigned prg = ((data >> 4) & 3) * 4;
  ROMBANK0 = ROMPAGE((prg + 0) % prg_pages); ROMBANK1 = ROMPAGE((prg + 1) % prg_pages);
  ROMBANK2 = ROMPAGE((prg + 2) % prg_pages); ROMBANK3 = ROMPAGE((prg + 3) % prg_pages);
  if (NesHeader.byVRomSize) {
    unsigned chr = (data & 15) * 8, chr_pages = (unsigned)NesHeader.byVRomSize * 8;
    for (unsigned i = 0; i < 8; ++i) PPUBANK[i] = VROMPAGE((chr + i) % chr_pages);
    InfoNES_SetupChr();
  }
}
void Map140_Init() {
  Map0_Init(); MapperInit = Map140_Init; MapperSram = Map140_Sram; Map140_Sram(0x6000, 0);
}
