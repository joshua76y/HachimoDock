/*
 * Copyright(c) Jianjun Jiang <8192542@qq.com>
 * Mobile phone: +86-18665388956
 * QQ: 8192542
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include <xnes.h>

static const uint16_t mirror_lookup[5][4] = {
	{ 0, 0, 1, 1 },
	{ 0, 1, 0, 1 },
	{ 0, 1, 2, 3 },
	{ 0, 0, 0, 0 },
	{ 1, 1, 1, 1 },
};

static inline uint16_t mirror_address(uint8_t mode, uint16_t addr)
{
	addr = (addr - 0x2000) & 0x0fff;
	uint16_t table = addr >> 10;
	uint16_t offset = addr & 0x3ff;
	return 0x2000 + (mirror_lookup[mode][table] << 10) + offset;
}

static inline uint8_t ppu_read_palette(struct xnes_ppu_t * ppu, uint16_t addr)
{
	if((addr >= 16) && ((addr & 0x3) == 0))
		addr -= 16;
	return ppu->palette_data[addr];
}

static inline void ppu_write_palette(struct xnes_ppu_t * ppu, uint16_t addr, uint8_t val)
{
	if((addr >= 16) && ((addr & 0x3) == 0))
		addr -= 16;
	ppu->palette_data[addr] = val;
}

static uint8_t ppu_read8(struct xnes_ppu_t * ppu, uint16_t addr)
{
	struct xnes_ctx_t * ctx = ppu->ctx;

	addr &= 0x3fff;
	switch(addr >> 13)
	{
	/* [0x0000, 0x1FFF] */
	case 0:
		return xnes_cartridge_mapper_ppu_read(ctx, addr);

	/* [0x2000, 0x3FFF] */
	case 1:
		switch(addr)
		{
		case 0x2000 ... 0x3eff:
			return ppu->name_table_data[mirror_address(ctx->cartridge->mirror, addr) & 0x7ff];
		case 0x3f00 ... 0x3fff:
			return ppu_read_palette(ppu, addr & 0x1f);
		default:
			break;
		}
		break;

	default:
		break;
	}
	return 0;
}

static void ppu_write8(struct xnes_ppu_t * ppu, uint16_t addr, uint8_t val)
{
	struct xnes_ctx_t * ctx = ppu->ctx;

	addr &= 0x3fff;
	switch(addr >> 13)
	{
	/* [0x0000, 0x1FFF] */
	case 0:
		xnes_cartridge_mapper_ppu_write(ctx, addr, val);
		break;

	/* [0x2000, 0x3FFF] */
	case 1:
		switch(addr)
		{
		case 0x2000 ... 0x3eff:
			ppu->name_table_data[mirror_address(ctx->cartridge->mirror, addr) & 0x7ff] = val;
			break;
		case 0x3f00 ... 0x3fff:
			ppu_write_palette(ppu, addr & 0x1f, val);
			break;
		default:
			break;
		}
		break;

	default:
		break;
	}
}

static void ppu_nmi_change(struct xnes_ppu_t * ppu)
{
	uint8_t nmi = ppu->nmi_output && ppu->nmi_occurred;
	if(nmi && !ppu->nmi_previous)
		ppu->nmi_delay = 15;
	ppu->nmi_previous = nmi;
}

static void ppu_write_control(struct xnes_ppu_t * ppu, uint8_t val)
{
	ppu->flag_name_table = (val >> 0) & 3;
	ppu->flag_increment = (val >> 2) & 1;
	ppu->flag_sprite_table = (val >> 3) & 1;
	ppu->flag_background_table = (val >> 4) & 1;
	ppu->flag_sprite_size = (val >> 5) & 1;
	ppu->flag_master_slave = (val >> 6) & 1;
	ppu->nmi_output = (((val >> 7) & 1) == 1);
	ppu_nmi_change(ppu);
	ppu->t = (ppu->t & 0xF3FF) | (((uint16_t)(val) & 0x03) << 10);
}

static void ppu_write_mask(struct xnes_ppu_t * ppu, uint8_t val)
{
	ppu->flag_grayscale = (val >> 0) & 1;
	ppu->flag_show_left_background = (val >> 1) & 1;
	ppu->flag_show_left_sprites = (val >> 2) & 1;
	ppu->flag_show_background = (val >> 3) & 1;
	ppu->flag_show_sprites = (val >> 4) & 1;
	ppu->flag_red_tint = (val >> 5) & 1;
	ppu->flag_green_tint = (val >> 6) & 1;
	ppu->flag_blue_tint = (val >> 7) & 1;
}

static inline void ppu_write_oam_address(struct xnes_ppu_t * ppu, uint8_t val)
{
	ppu->oam_address = val;
}

static uint8_t ppu_read_status(struct xnes_ppu_t * ppu)
{
	uint8_t result = ppu->reg & 0x1F;
	result |= ppu->flag_sprite_overflow << 5;
	result |= ppu->flag_sprite_zero_hit << 6;
	if(ppu->nmi_occurred)
		result |= 1 << 7;
	ppu->nmi_occurred = 0;
	ppu_nmi_change(ppu);
	ppu->w = 0;
	return result;
}

static uint8_t ppu_read_oam_data(struct xnes_ppu_t * ppu)
{
	uint8_t data = ppu->oam_data[ppu->oam_address];
	if((ppu->oam_address & 0x03) == 0x02)
		data = data & 0xE3;
	return data;
}

static void ppu_write_oam_data(struct xnes_ppu_t * ppu , uint8_t val)
{
	ppu->oam_data[ppu->oam_address] = val;
	ppu->oam_address++;
}

static void ppu_write_scroll(struct xnes_ppu_t * ppu, uint8_t val)
{
	if(ppu->w == 0)
	{
		ppu->t = (ppu->t & 0xFFE0) | ((uint16_t)val >> 3);
		ppu->x = val & 0x07;
		ppu->w = 1;
	}
	else
	{
		ppu->t = (ppu->t & 0x8FFF) | (((uint16_t)val & 0x07) << 12);
		ppu->t = (ppu->t & 0xFC1F) | (((uint16_t)val & 0xF8) << 2);
		ppu->w = 0;
	}
}

static void ppu_write_address(struct xnes_ppu_t * ppu, uint8_t val)
{
	if(ppu->w == 0)
	{
		ppu->t = (ppu->t & 0x80FF) | (((uint16_t)(val) & 0x3F) << 8);
		ppu->w = 1;
	}
	else
	{
		ppu->t = (ppu->t & 0xFF00) | (uint16_t)(val);
		ppu->v = ppu->t;
		ppu->w = 0;
	}
}

static uint8_t ppu_read_data(struct xnes_ppu_t * ppu)
{
	uint8_t val = ppu_read8(ppu, ppu->v);
	if((ppu->v % 0x4000) < 0x3F00)
	{
		uint8_t buffered = ppu->buffered_data;
		ppu->buffered_data = val;
		val = buffered;
	}
	else
		ppu->buffered_data = ppu_read8(ppu, ppu->v - 0x1000);
	if(ppu->flag_increment == 0)
		ppu->v += 1;
	else
		ppu->v += 32;
	return val;
}

static void ppu_write_data(struct xnes_ppu_t * ppu, uint8_t val)
{
	ppu_write8(ppu, ppu->v, val);
	if(ppu->flag_increment == 0)
		ppu->v += 1;
	else
		ppu->v += 32;
}



static void ppu_increment_y(struct xnes_ppu_t * ppu)
{
	if((ppu->v & 0x7000) != 0x7000)
		ppu->v += 0x1000;
	else
	{
		ppu->v &= 0x8FFF;
		uint16_t y = (ppu->v & 0x03E0) >> 5;
		if(y == 29)
		{
			y = 0;
			ppu->v ^= 0x0800;
		}
		else if(y == 31)
			y = 0;
		else
			y++;
		ppu->v = (ppu->v & 0xFC1F) | (y << 5);
	}
}

static void ppu_copy_x(struct xnes_ppu_t * ppu)
{
	ppu->v = (ppu->v & 0xFBE0) | (ppu->t & 0x041F);
}

static void ppu_copy_y(struct xnes_ppu_t * ppu)
{
	ppu->v = (ppu->v & 0x841F) | (ppu->t & 0x7BE0);
}

static void ppu_set_vertical_blank(struct xnes_ppu_t * ppu)
{
	uint8_t * p = ppu->front;
	ppu->front = ppu->back;
	ppu->back = p;
	ppu->nmi_occurred = 1;
	ppu_nmi_change(ppu);
}

static void ppu_clear_vertical_blank(struct xnes_ppu_t * ppu)
{
	ppu->nmi_occurred = 0;
	ppu_nmi_change(ppu);
}

/* ===================== scanline renderer =====================
 * The original core advanced one dot at a time and re-derived tile data plus
 * sprite coverage for every single pixel: ~89k dots per frame, each paying a
 * full call chain, which dominated frame time on the P4. Rendering a whole
 * scanline at once keeps register and scroll semantics but does the tile work
 * once per group instead of once per pixel.
 */

static uint32_t ppu_fetch_sprite_pattern(struct xnes_ppu_t * ppu, int i, int row);

/* palette_data with the $3F10/$3F14/... mirrors resolved, so the pixel loops
 * index one flat 32-entry table. */
static void ppu_line_palette(struct xnes_ppu_t * ppu, uint8_t * lut)
{
	for(int i = 0; i < 32; i++)
		lut[i] = ppu_read_palette(ppu, (uint16_t)i) & 0x3f;
}

static void ppu_render_bg_line(struct xnes_ppu_t * ppu, const uint8_t * lut,
                               uint8_t * dst, uint8_t * opaque)
{
	const uint8_t mirror = ppu->ctx->cartridge->mirror;
	int fine_x = ppu->x;
	int fine_y = (ppu->v >> 12) & 7;
	int coarse_x0 = ppu->v & 0x1F;
	int nt_x = (ppu->v >> 10) & 1;
	int nt_y_bit = (ppu->v >> 11) & 1;
	int coarse_y = (ppu->v >> 5) & 0x1F;
	uint16_t pat_base = ppu->flag_background_table ? 0x1000 : 0x0000;
	uint8_t bg = lut[0];

	for(int tile = 0; tile < 33; tile++)
	{
		int cx = coarse_x0 + tile;
		int wrap = cx >> 5;
		cx &= 0x1F;
		int sel = ((nt_x ^ wrap) << 10) | (nt_y_bit << 11);

		uint16_t nt_addr = (uint16_t)(0x2000 | sel | (coarse_y << 5) | cx);
		uint8_t tile_index = ppu->name_table_data[mirror_address(mirror, nt_addr) & 0x7FF];

		uint16_t at_addr = (uint16_t)(0x23C0 | sel | ((coarse_y >> 2) << 3) | (cx >> 2));
		uint8_t attr = ppu->name_table_data[mirror_address(mirror, at_addr) & 0x7FF];
		uint8_t pal = (uint8_t)((attr >> (((coarse_y & 2) << 1) | (cx & 2))) & 3);
		uint16_t pal_base = (uint16_t)(0x10 | ((uint16_t)pal << 2));

		uint16_t addr = (uint16_t)(pat_base + (uint16_t)tile_index * 16 + fine_y);
		uint8_t lo = xnes_cartridge_mapper_ppu_read(ppu->ctx, addr);
		uint8_t hi = xnes_cartridge_mapper_ppu_read(ppu->ctx, addr + 8);

		int px = tile * 8 - fine_x;
		for(int b = 0; b < 8; b++)
		{
			int x = px + b;
			if(x < 0)
				continue;
			if(x >= 256)
				return;
			int bit = 7 - b;
			uint8_t ci = (uint8_t)((((hi >> bit) & 1) << 1) | ((lo >> bit) & 1));
			if(ci)
			{
				dst[x] = lut[pal_base + ci];
				opaque[x] = 1;
			}
			else
			{
				dst[x] = bg;
				opaque[x] = 0;
			}
		}
	}
}

static void ppu_render_sprite_line(struct xnes_ppu_t * ppu, const uint8_t * lut,
                                   uint8_t * dst, const uint8_t * opaque)
{
	int h = ppu->flag_sprite_size ? 16 : 8;
	int y = ppu->scanline;
	int drawn = 0;
	uint8_t used[32];   /* which pixels already have an opaque sprite */
	memset(used, 0, sizeof(used));

	for(int i = 0; i < 64; i++)
	{
		int row = y - (int)ppu->oam_data[i * 4];
		if(row < 0 || row >= h)
			continue;
		if(drawn >= 8)
		{
			ppu->flag_sprite_overflow = 1;
			break;
		}
		drawn++;

		uint32_t pattern = ppu_fetch_sprite_pattern(ppu, i, row);
		uint8_t attr = ppu->oam_data[i * 4 + 2];
		int x0 = (int)ppu->oam_data[i * 4 + 3];
		int bg_priority = (attr & 0x20) != 0;
		uint16_t pal_base = (uint16_t)(0x10 | ((uint16_t)(attr & 3) << 2));

		for(int b = 0; b < 8; b++)
		{
			int x = x0 + b;
			if(x < 0)
				continue;
			if(x >= 256)
				break;
			uint8_t ci = (uint8_t)((pattern >> ((7 - b) * 4)) & 0x0F);
			if((ci & 3) == 0)
				continue;
			/* Sprite 0 hit: opaque sprite 0 over opaque background, x in [8,254]. */
			if(i == 0 && x >= 8 && x < 255 && opaque[x])
				ppu->flag_sprite_zero_hit = 1;
			if(!ppu->flag_show_left_sprites && x < 8)
				continue;
			if(used[x >> 3] & (1 << (x & 7)))
				continue;
			used[x >> 3] |= (uint8_t)(1 << (x & 7));
			if(bg_priority && opaque[x])
				continue;
			dst[x] = lut[pal_base + (ci & 3)];
		}
	}
}

void xnes_ppu_render_current_line(struct xnes_ppu_t * ppu);

static void ppu_render_scanline(struct xnes_ppu_t * ppu)
{
	int y = ppu->scanline;
	if(y >= 240)
		return;

	uint8_t *dst = &ppu->back[y << 8];
	uint8_t lut[32];
	uint8_t opaque[256];

	ppu_line_palette(ppu, lut);
	memset(opaque, 0, sizeof(opaque));

	if(ppu->flag_show_background)
	{
		ppu_render_bg_line(ppu, lut, dst, opaque);
		/* Left 8 pixels are forced to the backdrop colour when the mask bit is
		 * clear, and must not contribute to sprite 0 hit. */
		if(!ppu->flag_show_left_background)
		{
			memset(dst, lut[0], 8);
			memset(opaque, 0, 8);
		}
	}
	else
	{
		memset(dst, lut[0], 256);
	}

	if(ppu->flag_show_sprites)
		ppu_render_sprite_line(ppu, lut, dst, opaque);

}

static uint32_t ppu_fetch_sprite_pattern(struct xnes_ppu_t * ppu, int i, int row)
{
	uint8_t tile = ppu->oam_data[i * 4 + 1];
	uint8_t attributes = ppu->oam_data[i * 4 + 2];
	uint16_t addr;
	if(ppu->flag_sprite_size == 0)
	{
		if((attributes & 0x80) == 0x80)
			row = 7 - row;
		uint8_t table = ppu->flag_sprite_table;
		addr = 0x1000 * (uint16_t)(table) + (uint16_t)(tile) * 16 + (uint16_t)(row);
	}
	else
	{
		if((attributes & 0x80) == 0x80)
			row = 15 - row;
		uint8_t table = tile & 1;
		tile &= 0xFE;
		if(row > 7)
		{
			tile++;
			row -= 8;
		}
		addr = 0x1000 * (uint16_t)(table) + (uint16_t)(tile) * 16 + (uint16_t)(row);
	}
	uint8_t a = (attributes & 3) << 2;
	uint8_t low_tile_byte = ppu_read8(ppu, addr);
	uint8_t high_tile_byte = ppu_read8(ppu, addr + 8);
	uint32_t data = 0;
	for(int i = 0; i < 8; i++)
	{
		uint32_t p1, p2;
		if((attributes & 0x40) == 0x40)
		{
			p1 = (low_tile_byte & 1) << 0;
			p2 = (high_tile_byte & 1) << 1;
			low_tile_byte >>= 1;
			high_tile_byte >>= 1;
		}
		else
		{
			p1 = (low_tile_byte & 0x80) >> 7;
			p2 = (high_tile_byte & 0x80) >> 6;
			low_tile_byte <<= 1;
			high_tile_byte <<= 1;
		}
		data <<= 4;
		data |= (uint32_t)(a | p1 | p2);
	}
	return data;
}



static void ppu_tick(struct xnes_ppu_t * ppu)
{
	if(ppu->nmi_delay > 0)
	{
		ppu->nmi_delay--;
		if((ppu->nmi_delay == 0) && ppu->nmi_output && ppu->nmi_occurred)
			xnes_cpu_trigger_nmi(&ppu->ctx->cpu);
	}

	if(ppu->flag_show_background != 0 || ppu->flag_show_sprites != 0)
	{
		if(ppu->f == 1 && ppu->scanline == 261 && ppu->cycles == 339)
		{
			ppu->cycles = 0;
			ppu->scanline = 0;
			ppu->frame++;
			ppu->f ^= 1;
			return;
		}
	}
	ppu->cycles++;
	if(ppu->cycles > 340)
	{
		ppu->cycles = 0;
		ppu->scanline++;
		if(ppu->scanline > 261)
		{
			ppu->scanline = 0;
			ppu->frame++;
			ppu->f ^= 1;
		}
	}
}

#ifdef XNES_PROFILE
extern uint32_t g_xnes_ppu_prof[4];
#include "esp_cpu.h"
#endif

static void ppu_step_one(struct xnes_ppu_t * ppu)
{
#ifdef XNES_PROFILE
	uint32_t prof_t = esp_cpu_get_cycle_count();
	uint32_t prof_t2;
#endif
	ppu_tick(ppu);

	int line = ppu->scanline;
	int dot = ppu->cycles;

#ifdef XNES_PROFILE
	prof_t2 = esp_cpu_get_cycle_count();
	g_xnes_ppu_prof[0] += prof_t2 - prof_t;
	prof_t = prof_t2;
#endif

	if(line < 240)
	{
		if(dot == 1)
		{
			/* The whole line is drawn here. Scroll/mask writes the game performs
			 * during HBlank therefore apply from the next line on, which matches
			 * how raster splits (status bars, parallax bands) are authored. */
			ppu_render_scanline(ppu);
#ifdef XNES_PROFILE
			prof_t2 = esp_cpu_get_cycle_count();
			g_xnes_ppu_prof[1] += prof_t2 - prof_t;
			prof_t = prof_t2;
#endif
		}
		if(dot == 256)
			ppu_increment_y(ppu);
		else if(dot == 257)
			ppu_copy_x(ppu);
	}
	else if(line == 261)
	{
		if(dot == 257)
			ppu_copy_x(ppu);
		else if(dot >= 280 && dot <= 304)
			ppu_copy_y(ppu);
	}

	if(line == 241 && dot == 1)
		ppu_set_vertical_blank(ppu);
	if(line == 261 && dot == 1)
	{
		ppu_clear_vertical_blank(ppu);
		ppu->flag_sprite_zero_hit = 0;
		ppu->flag_sprite_overflow = 0;
	}
#ifdef XNES_PROFILE
	g_xnes_ppu_prof[2] += esp_cpu_get_cycle_count() - prof_t;
#endif
}

void xnes_ppu_init(struct xnes_ppu_t * ppu, struct xnes_ctx_t * ctx)
{
	ppu->ctx = ctx;
	/* Two 61440-byte planes, allocated on their own so the context struct
	 * stays small and hot. Written sequentially per scanline, which is
	 * cache-friendly even when the allocator places them in PSRAM. */
	ppu->front_buf = (uint8_t *)xnes_malloc(256 * 240);
	ppu->back_buf = (uint8_t *)xnes_malloc(256 * 240);
	if(ppu->front_buf)
		xnes_memset(ppu->front_buf, 0, 256 * 240);
	if(ppu->back_buf)
		xnes_memset(ppu->back_buf, 0, 256 * 240);
	ppu->front = ppu->front_buf;
	ppu->back = ppu->back_buf;
	xnes_ppu_reset(ppu);
}

void xnes_ppu_reset(struct xnes_ppu_t * ppu)
{
	ppu->cycles = 340;
	ppu->scanline = 240;
	ppu->frame = 0;
	ppu_write_control(ppu, 0);
	ppu_write_mask(ppu, 0);
	ppu_write_oam_address(ppu, 0);
}

/* Advance n dots in one call. xnes_step() feeds three dots per emulated CPU
 * cycle, so batching turns ~89k calls per frame into ~10k and keeps the hot
 * per-dot work inside one tight loop. */
void xnes_ppu_render_current_line(struct xnes_ppu_t * ppu)
{
	ppu_render_scanline(ppu);
}

void xnes_ppu_step_n(struct xnes_ppu_t * ppu, int n)
{
	int map = ppu->ctx->mapper_ppu_active;
	for(int k = 0; k < n; k++)
	{
		ppu_step_one(ppu);
		if(map)
			xnes_cartridge_mapper_ppu_step(ppu->ctx);
	}
}

void xnes_ppu_step(struct xnes_ppu_t * ppu)
{
	ppu_step_one(ppu);
	if(ppu->ctx->mapper_ppu_active)
		xnes_cartridge_mapper_ppu_step(ppu->ctx);
}

uint8_t xnes_ppu_read_register(struct xnes_ppu_t * ppu, uint16_t addr)
{
	switch(addr)
	{
	case 0x2000: /* PPU_CTRL - write */
		break;
	case 0x2001: /* PPU_MASK - write */
		break;
	case 0x2002: /* PPU_STATUS - read */
		return ppu_read_status(ppu);
	case 0x2003: /* OAM_ADDR - write */
		break;
	case 0x2004: /* OAM_DATA - read/write */
		return ppu_read_oam_data(ppu);
	case 0x2005: /* PPU_SCROLL - write 2x */
		break;
	case 0x2006: /* PPU_ADDR - write 2x */
		break;
	case 0x2007: /* PPU_DATA - read/write */
		return ppu_read_data(ppu);
	default:
		break;
	}
	return 0;
}

void xnes_ppu_write_register(struct xnes_ppu_t * ppu, uint16_t addr, uint8_t val)
{
	ppu->reg = val;
	switch(addr)
	{
	case 0x2000: /* PPU_CTRL - write */
		ppu_write_control(ppu, val);
		break;
	case 0x2001: /* PPU_MASK - write */
		ppu_write_mask(ppu, val);
		break;
	case 0x2002: /* PPU_STATUS - read */
		break;
	case 0x2003: /* OAM_ADDR - write */
		ppu_write_oam_address(ppu, val);
		break;
	case 0x2004: /* OAM_DATA - read/write */
		ppu_write_oam_data(ppu, val);
		break;
	case 0x2005: /* PPU_SCROLL - write 2x */
		ppu_write_scroll(ppu, val);
		break;
	case 0x2006: /* PPU_ADDR - write 2x */
		ppu_write_address(ppu, val);
		break;
	case 0x2007: /* PPU_DATA - read/write */
		ppu_write_data(ppu, val);
		break;
	default:
		break;
	}
}

uint8_t xnes_ppu_is_white_pixel(struct xnes_ppu_t * ppu, int x, int y)
{
	return (ppu->front[(y << 8) + x] == 0x30) ? 1 : 0;
}
