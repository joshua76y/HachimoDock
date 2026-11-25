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
