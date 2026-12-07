/* Namco 163 banking and scanline-granularity IRQ for InfoNES.
 * Register layout: https://www.nesdev.org/wiki/Namco_163
 * Expansion wavetable RAM is exposed to the CPU; expansion audio synthesis
 * is not yet implemented by the host's five-channel APU. */
static BYTE map19_chr[12], map19_chr_mode, map19_ram[128], map19_ram_addr;
static unsigned map19_irq_count;
static bool map19_irq_enabled;

static void map19_refresh_chr() {
  for (unsigned i = 0; i < 12; ++i) {
    BYTE bank = map19_chr[i];
    bool nametable = i >= 8 || !(map19_chr_mode & (i < 4 ? 0x40 : 0x80));
    if (bank >= 0xe0 && nametable) PPUBANK[i] = VRAMPAGE(bank & 1);
    else if (NesHeader.byVRomSize) PPUBANK[i] = VROMPAGE(bank % (NesHeader.byVRomSize * 8));
    else PPUBANK[i] = CRAMPAGE(bank & 7);
    if (i >= 8) PPUBANK[i + 4] = PPUBANK[i];
  }
  InfoNES_SetupChr();
}
void Map19_Write(WORD addr, BYTE data) {
  unsigned reg = (addr - 0x8000u) >> 11;
  if (reg < 12) { map19_chr[reg] = data; map19_refresh_chr(); return; }
  unsigned banks = (unsigned)NesHeader.byRomSize * 2;
  switch (reg) {
    case 12: ROMBANK0 = ROMPAGE((data & 63) % banks); break;
    case 13: ROMBANK1 = ROMPAGE((data & 63) % banks); map19_chr_mode = data; map19_refresh_chr(); break;
    case 14: ROMBANK2 = ROMPAGE((data & 63) % banks); break;
    case 15: map19_ram_addr = data; break;
  }
}
void Map19_Apu(WORD addr, BYTE data) {
  switch (addr & 0xf800) {
    case 0x4800:
      map19_ram[map19_ram_addr & 127] = data;
      if (map19_ram_addr & 128) map19_ram_addr = 128 | ((map19_ram_addr + 1) & 127);
      break;
    case 0x5000: map19_irq_count = (map19_irq_count & 0x7f00) | data; break;
    case 0x5800: map19_irq_count = (map19_irq_count & 0xff) | ((data & 127) << 8); map19_irq_enabled = (data & 128) != 0; break;
  }
}
BYTE Map19_ReadApu(WORD addr) {
  switch (addr & 0xf800) {
    case 0x4800: {
      BYTE data = map19_ram[map19_ram_addr & 127];
      if (map19_ram_addr & 128) map19_ram_addr = 128 | ((map19_ram_addr + 1) & 127);
      return data;
    }
    case 0x5000: return map19_irq_count & 255;
    case 0x5800: return ((map19_irq_count >> 8) & 127) | (map19_irq_enabled ? 128 : 0);
    default: return addr >> 8;
  }
}
void Map19_HSync() {
  if (map19_irq_enabled && map19_irq_count < 0x7fff) {
    map19_irq_count += STEP_PER_SCANLINE;
    if (map19_irq_count >= 0x7fff) { map19_irq_count = 0x7fff; IRQ_REQ; }
  }
}
void Map19_Init() {
  MapperInit = Map19_Init; MapperWrite = Map19_Write; MapperSram = Map0_Sram;
  MapperApu = Map19_Apu; MapperReadApu = Map19_ReadApu;
  MapperVSync = Map0_VSync; MapperHSync = Map19_HSync;
  MapperPPU = Map0_PPU; MapperRenderScreen = Map0_RenderScreen;
  SRAMBANK = SRAM;
  ROMBANK0 = ROMPAGE(0); ROMBANK1 = ROMPAGE(1);
  ROMBANK2 = ROMLASTPAGE(1); ROMBANK3 = ROMLASTPAGE(0);
  memset(map19_ram, 0, sizeof(map19_ram));
  for (unsigned i = 0; i < 12; ++i) map19_chr[i] = i < 8 ? i : 0xe0 | (i & 1);
  map19_chr_mode = map19_ram_addr = 0; map19_irq_count = 0; map19_irq_enabled = false;
  map19_refresh_chr(); K6502_Set_Int_Wiring(1, 1);
}
