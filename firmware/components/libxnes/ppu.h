#ifndef __XNES_PPU_H__
#define __XNES_PPU_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <xnesconf.h>
#include <cpu.h>

struct xnes_ctx_t;

struct xnes_ppu_t {
	struct xnes_ctx_t * ctx;

	int cycles;
	int scanline;
	uint64_t frame;

	uint8_t palette_data[32];
	uint8_t name_table_data[2048];
	uint8_t oam_data[256];
	uint8_t oam_address;
	/* Pixel planes are allocated separately (see xnes_ppu_init) instead of
	 * being embedded in the context: keeping them out of the struct shrinks
	 * the context to ~1.4 KiB, which lets all hot CPU/PPU/APU state live in
	 * fast internal RAM while the planes stay in slower external memory. */
	uint8_t *front_buf;
	uint8_t *back_buf;
	uint8_t * front;
	uint8_t * back;

	uint16_t v;
	uint16_t t;
	uint8_t x;
	uint8_t w;
	uint8_t f;

	uint8_t reg;

	uint8_t nmi_occurred;
	uint8_t nmi_output;
	uint8_t nmi_previous;
	uint8_t nmi_delay;

	uint8_t name_table_byte;
	uint8_t attributeTableByte;
	uint8_t low_tile_byte;
	uint8_t high_tile_byte;
	uint64_t tile_data;

	int sprite_count;
	uint32_t sprite_patterns[8];
	uint8_t sprite_positions[8];
	uint8_t sprite_priorities[8];
	uint8_t sprite_indexes[8];

	uint8_t flag_name_table;
	uint8_t flag_increment;
	uint8_t flag_sprite_table;
	uint8_t flag_background_table;
	uint8_t flag_sprite_size;
	uint8_t flag_master_slave;

	uint8_t flag_grayscale;
	uint8_t flag_show_left_background;
	uint8_t flag_show_left_sprites;
	uint8_t flag_show_background;
	uint8_t flag_show_sprites;
	uint8_t flag_red_tint;
	uint8_t flag_green_tint;
	uint8_t flag_blue_tint;

	uint8_t flag_sprite_zero_hit;
	uint8_t flag_sprite_overflow;

	uint8_t buffered_data;
};

void xnes_ppu_init(struct xnes_ppu_t * ppu, struct xnes_ctx_t * ctx);
void xnes_ppu_reset(struct xnes_ppu_t * ppu);
void xnes_ppu_step(struct xnes_ppu_t * ppu);
void xnes_ppu_step_n(struct xnes_ppu_t * ppu, int n);

/* ---------------------------------------------------------------------------
 * Inlined dot advance.
 *
 * xnes_step() feeds three PPU dots per emulated CPU cycle, i.e. ~89k dots per
 * frame. Calling a function for each of them dominated frame time, so the
 * counter/flag work lives here as inline code and only the once-per-line
 * renderer stays out of line.
 */
void xnes_ppu_render_current_line(struct xnes_ppu_t * ppu);

static inline void xnes_ppu_set_vblank_inline(struct xnes_ppu_t * ppu)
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

static inline void xnes_ppu_clear_vblank_inline(struct xnes_ppu_t * ppu)
{
	ppu->nmi_occurred = 0;
	uint8_t nmi = (uint8_t)(ppu->nmi_output && ppu->nmi_occurred);
	if(nmi && !ppu->nmi_previous)
		ppu->nmi_delay = 15;
	ppu->nmi_previous = nmi;
}


uint8_t xnes_ppu_read_register(struct xnes_ppu_t * ppu, uint16_t addr);
void xnes_ppu_write_register(struct xnes_ppu_t * ppu, uint16_t addr, uint8_t val);
uint8_t xnes_ppu_is_white_pixel(struct xnes_ppu_t * ppu, int x, int y);

#ifdef __cplusplus
}
#endif

#endif /* __XNES_PPU_H__ */
