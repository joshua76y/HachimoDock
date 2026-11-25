#ifndef __XNES_H__
#define __XNES_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <xnesconf.h>
#include <cpu.h>
#include <dma.h>
#include <ppu.h>
#include <apu.h>
#include <controller.h>
#include <cartridge.h>

struct xnes_ctx_t {
	struct xnes_cpu_t cpu;
	struct xnes_dma_t dma;
	struct xnes_ppu_t ppu;
	struct xnes_apu_t apu;
	struct xnes_controller_t ctl;
	struct xnes_cartridge_t * cartridge;
	uint32_t palette[64];

	/* Cached from cartridge->mapper.ppu_step. The cartridge struct lives in
	 * PSRAM and is dereferenced once per PPU dot, so the pointer chase showed
	 * up as ~20% of frame time for mappers that do not even tick on PPU dots. */
	char mapper_ppu_active;
};

struct xnes_ctx_t * xnes_ctx_alloc(const void * buf, size_t len);
void xnes_ctx_free(struct xnes_ctx_t * ctx);
void xnes_reset(struct xnes_ctx_t * ctx);
void xnes_set_debugger(struct xnes_ctx_t * ctx, int (*debugger)(struct xnes_ctx_t *));
void xnes_set_speed(struct xnes_ctx_t * ctx, float speed);
void xnes_set_audio(struct xnes_ctx_t * ctx, void * data, void (*cb)(void *, float), int rate);
void xnes_set_palette(struct xnes_ctx_t * ctx, uint32_t * pal);
uint64_t xnes_step_frame(struct xnes_ctx_t * ctx);
uint32_t xnes_get_pixel(struct xnes_ctx_t * ctx, int x, int y);

/* Inlined dot advance: xnes_step() feeds three PPU dots per emulated CPU
 * cycle (~89k per frame). Doing the counter/flag work inline here removes a
 * function call per dot; only the once-per-line renderer stays out of line. */
void xnes_ppu_render_current_line(struct xnes_ppu_t * ppu);

static inline void xnes_ppu_advance(struct xnes_ppu_t * ppu, int dots)
{
	int map = ppu->ctx->mapper_ppu_active;

	for(int k = 0; k < dots; k++)
	{
		if(ppu->nmi_delay > 0)
		{
			ppu->nmi_delay--;
			if(ppu->nmi_delay == 0 && ppu->nmi_output && ppu->nmi_occurred)
				xnes_cpu_trigger_nmi(&ppu->ctx->cpu);
		}

		if((ppu->flag_show_background || ppu->flag_show_sprites)
		   && ppu->f == 1 && ppu->scanline == 261 && ppu->cycles == 339)
		{
			ppu->cycles = 0;
			ppu->scanline = 0;
			ppu->frame++;
			ppu->f ^= 1;
			if(map)
				xnes_cartridge_mapper_ppu_step(ppu->ctx);
			continue;
		}

		int dot = ++ppu->cycles;
		if(dot > 340)
		{
			ppu->cycles = 0;
			dot = 0;
			if(++ppu->scanline > 261)
			{
				ppu->scanline = 0;
				ppu->frame++;
				ppu->f ^= 1;
			}
		}

		int line = ppu->scanline;

		if(line < 240)
		{
			if(dot == 1)
				xnes_ppu_render_current_line(ppu);
			else if(dot == 256)
			{
				if((ppu->v & 0x7000) != 0x7000)
					ppu->v += 0x1000;
				else
				{
					ppu->v &= 0x8FFF;
					uint16_t cy = (ppu->v & 0x03E0) >> 5;
					if(cy == 29) { cy = 0; ppu->v ^= 0x0800; }
					else if(cy == 31) { cy = 0; }
					else { cy++; }
					ppu->v = (uint16_t)((ppu->v & 0xFC1F) | (cy << 5));
				}
			}
			else if(dot == 257)
				ppu->v = (uint16_t)((ppu->v & 0xFBE0) | (ppu->t & 0x041F));
		}
		else if(line == 261)
		{
			if(dot == 257)
				ppu->v = (uint16_t)((ppu->v & 0xFBE0) | (ppu->t & 0x041F));
			else if(dot >= 280 && dot <= 304)
				ppu->v = (uint16_t)((ppu->v & 0x841F) | (ppu->t & 0x7BE0));
		}

		if(line == 241 && dot == 1)
		{
			uint8_t * p = ppu->front;
			ppu->front = ppu->back;
			ppu->back = p;
			ppu->nmi_occurred = 1;
			uint8_t nmi = (uint8_t)(ppu->nmi_output && ppu->nmi_occurred);
			if(nmi && !ppu->nmi_previous)
				ppu->nmi_delay = 15;
			ppu->nmi_previous = nmi;
		}
		if(line == 261 && dot == 1)
		{
			ppu->nmi_occurred = 0;
			uint8_t nmi = (uint8_t)(ppu->nmi_output && ppu->nmi_occurred);
			if(nmi && !ppu->nmi_previous)
				ppu->nmi_delay = 15;
			ppu->nmi_previous = nmi;
			ppu->flag_sprite_zero_hit = 0;
			ppu->flag_sprite_overflow = 0;
		}

		if(map)
			xnes_cartridge_mapper_ppu_step(ppu->ctx);
	}
}




struct xnes_state_t {
	struct xnes_ctx_t * ctx;
	unsigned char * buffer;
	uint32_t length;
	uint32_t count;
	uint32_t in;
	uint32_t out;
};

struct xnes_state_t * xnes_state_alloc(struct xnes_ctx_t * ctx, int count);
void xnes_state_free(struct xnes_state_t * state);
void xnes_state_push(struct xnes_state_t * state);
void xnes_state_pop(struct xnes_state_t * state);

#ifdef __cplusplus
}
#endif

#endif /* __XNES_H__ */
