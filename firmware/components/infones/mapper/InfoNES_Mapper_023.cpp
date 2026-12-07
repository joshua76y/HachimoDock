/* Konami VRC2/VRC4 iNES 23 and 25 address variants.
 * https://www.nesdev.org/wiki/VRC2_and_VRC4
 * IRQ timing is advanced per InfoNES scanline, not per CPU instruction. */
static unsigned vrc4_chr[8], vrc4_prg[2], vrc4_swap;
static unsigned vrc4_irq_latch, vrc4_irq_counter, vrc4_irq_control;
static int vrc4_irq_prescaler;
static void vrc4_cpu_banks() {
  unsigned count = (unsigned)NesHeader.byRomSize * 2;
  BYTE *selected = ROMPAGE(vrc4_prg[0] % count);
  ROMBANK0 = vrc4_swap ? ROMLASTPAGE(1) : selected;
  ROMBANK1 = ROMPAGE(vrc4_prg[1] % count);
  ROMBANK2 = vrc4_swap ? selected : ROMLASTPAGE(1);
  ROMBANK3 = ROMLASTPAGE(0);
}
static void vrc4_chr_bank(unsigned bank) {
  if (NesHeader.byVRomSize) PPUBANK[bank] = VROMPAGE(vrc4_chr[bank] % (NesHeader.byVRomSize * 8));
  else PPUBANK[bank] = CRAMPAGE(vrc4_chr[bank] & 7);
  InfoNES_SetupChr();
}
static unsigned vrc4_register(WORD address) {
  if (MapperNo == 23) return ((address & 0x05) ? 1u : 0u) | ((address & 0x0a) ? 2u : 0u);
  return ((address & 0x0a) ? 1u : 0u) | ((address & 0x05) ? 2u : 0u);
}
static void vrc4_write(WORD address, BYTE data) {
  unsigned reg = vrc4_register(address);
  switch (address & 0xf000) {
    case 0x8000: vrc4_prg[0] = data & 31; vrc4_cpu_banks(); break;
    case 0xa000: vrc4_prg[1] = data & 31; vrc4_cpu_banks(); break;
    case 0x9000:
      if (reg == 2) { vrc4_swap = data & 2; vrc4_cpu_banks(); }
      else if (reg == 0) { static const int mirror[4] = {1, 0, 3, 2}; InfoNES_Mirroring(mirror[data & 3]); }
      break;
    case 0xb000: case 0xc000: case 0xd000: case 0xe000: {
      unsigned bank = ((address >> 12) - 0xb) * 2 + (reg >> 1);
      if (reg & 1) vrc4_chr[bank] = (vrc4_chr[bank] & 15) | ((data & 31) << 4);
      else vrc4_chr[bank] = (vrc4_chr[bank] & 0x1f0) | (data & 15);
      vrc4_chr_bank(bank); break;
    }
    case 0xf000:
      if (reg == 0) vrc4_irq_latch = (vrc4_irq_latch & 0xf0) | (data & 15);
      else if (reg == 1) vrc4_irq_latch = (vrc4_irq_latch & 15) | ((data & 15) << 4);
      else if (reg == 2) { vrc4_irq_control = data & 7; vrc4_irq_prescaler = 341; if (data & 2) vrc4_irq_counter = vrc4_irq_latch; }
      else vrc4_irq_control = (vrc4_irq_control & ~2u) | ((vrc4_irq_control & 1u) << 1);
      break;
  }
}
static void vrc4_tick() {
  if (vrc4_irq_counter == 255) { vrc4_irq_counter = vrc4_irq_latch; IRQ_REQ; }
  else ++vrc4_irq_counter;
}
void Map23_HSync() {
  if (!(vrc4_irq_control & 2)) return;
  if (vrc4_irq_control & 4) { for (int i = 0; i < STEP_PER_SCANLINE; ++i) vrc4_tick(); }
  else { vrc4_irq_prescaler -= STEP_PER_SCANLINE * 3; if (vrc4_irq_prescaler <= 0) { vrc4_irq_prescaler += 341; vrc4_tick(); } }
}
void Map23_Write(WORD address, BYTE data) { vrc4_write(address, data); }
void Map25_Write(WORD address, BYTE data) { vrc4_write(address, data); }
static void vrc4_init() {
  MapperWrite = vrc4_write; MapperSram = Map0_Sram; MapperApu = Map0_Apu; MapperReadApu = Map0_ReadApu;
  MapperVSync = Map0_VSync; MapperHSync = Map23_HSync; MapperPPU = Map0_PPU; MapperRenderScreen = Map0_RenderScreen;
  SRAMBANK = SRAM; vrc4_prg[0] = 0; vrc4_prg[1] = 1; vrc4_swap = 0; vrc4_cpu_banks();
  vrc4_irq_latch = vrc4_irq_counter = vrc4_irq_control = 0; vrc4_irq_prescaler = 341;
  for (unsigned i = 0; i < 8; ++i) vrc4_chr[i] = i;
  for (unsigned i = 0; i < 8; ++i) vrc4_chr_bank(i);
  K6502_Set_Int_Wiring(1, 1);
}
void Map23_Init() { MapperInit = Map23_Init; vrc4_init(); }
void Map25_Init() { MapperInit = Map25_Init; vrc4_init(); }
