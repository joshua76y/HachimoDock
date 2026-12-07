/* Jaleco SS88006 (iNES mapper 18). CPU-timer IRQ is resolved once per
 * scanline by this InfoNES core. https://www.nesdev.org/wiki/INES_Mapper_018 */
static unsigned map18_prg[3], map18_chr[8], map18_irq_reload, map18_irq_count, map18_irq_control;
static BYTE map18_ram_control;
bool Map18_CanRead() { return (map18_ram_control & 1) != 0; }
bool Map18_CanWrite() { return (map18_ram_control & 3) == 3; }
static unsigned map18_nibble(unsigned old, unsigned high, BYTE data) {
  return high ? ((old & 15) | ((data & 15) << 4)) : ((old & 0xf0) | (data & 15));
}
void Map18_Write(WORD address, BYTE data) {
  unsigned block = address & 0xf000, reg = address & 3;
  if (block == 0x8000 || (block == 0x9000 && reg < 2)) {
    unsigned bank = block == 0x8000 ? reg / 2 : 2;
    map18_prg[bank] = map18_nibble(map18_prg[bank], reg & 1, data) & 63;
    unsigned page = map18_prg[bank] % (NesHeader.byRomSize * 2);
    if (bank == 0) ROMBANK0 = ROMPAGE(page);
    else if (bank == 1) ROMBANK1 = ROMPAGE(page);
    else ROMBANK2 = ROMPAGE(page);
  } else if (block == 0x9000 && reg == 2) {
    map18_ram_control = data & 3;
  } else if (block >= 0xa000 && block <= 0xd000) {
    unsigned bank = ((block >> 12) - 0xa) * 2 + reg / 2;
    map18_chr[bank] = map18_nibble(map18_chr[bank], reg & 1, data);
    if (NesHeader.byVRomSize) PPUBANK[bank] = VROMPAGE(map18_chr[bank] % (NesHeader.byVRomSize * 8));
    else PPUBANK[bank] = CRAMPAGE(map18_chr[bank] & 7);
    InfoNES_SetupChr();
  } else if (block == 0xe000) {
    unsigned shift = reg * 4, mask = 15u << shift;
    map18_irq_reload = (map18_irq_reload & ~mask) | ((data & 15u) << shift);
  } else if (block == 0xf000) {
    if (reg == 0) map18_irq_count = map18_irq_reload;
    else if (reg == 1) map18_irq_control = data & 15;
    else if (reg == 2) { static const int mirror[4] = {0, 1, 3, 2}; InfoNES_Mirroring(mirror[data & 3]); }
  }
}
void Map18_HSync() {
  if (!(map18_irq_control & 1)) return;
  unsigned mask = (map18_irq_control & 8) ? 0x000f : (map18_irq_control & 4) ? 0x00ff : (map18_irq_control & 2) ? 0x0fff : 0xffff;
  unsigned low = map18_irq_count & mask;
  if (low < STEP_PER_SCANLINE) { IRQ_REQ; }
  map18_irq_count = (map18_irq_count & ~mask) | ((low - STEP_PER_SCANLINE) & mask);
}
void Map18_Init() {
  MapperInit = Map18_Init; MapperWrite = Map18_Write; MapperSram = Map0_Sram;
  MapperApu = Map0_Apu; MapperReadApu = Map0_ReadApu; MapperVSync = Map0_VSync;
  MapperHSync = Map18_HSync; MapperPPU = Map0_PPU; MapperRenderScreen = Map0_RenderScreen;
  SRAMBANK = SRAM; map18_ram_control = 0; map18_irq_reload = map18_irq_count = map18_irq_control = 0;
  for (unsigned i = 0; i < 3; ++i) map18_prg[i] = i;
  ROMBANK0 = ROMPAGE(0); ROMBANK1 = ROMPAGE(1); ROMBANK2 = ROMLASTPAGE(1); ROMBANK3 = ROMLASTPAGE(0);
  for (unsigned i = 0; i < 8; ++i) {
    map18_chr[i] = i;
    PPUBANK[i] = NesHeader.byVRomSize ? VROMPAGE(i % (NesHeader.byVRomSize * 8)) : CRAMPAGE(i);
  }
  InfoNES_SetupChr(); K6502_Set_Int_Wiring(1, 1);
}
