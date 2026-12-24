/* The texture loader (tex_init_tables, tex_load_list: asm/game/0601EBA8.s):
 * uploads texture pixels and colour tables into VDP1 VRAM and fills the
 * descriptor tables models and sprites name their textures by. See
 * docs/textures.md. */
#ifndef PORT_COMMON_TEX_H
#define PORT_COMMON_TEX_H

#include <stdint.h>

#include "gmem.h"
#include "model.h"

#define TEX_MODEL_MAX   768   /* model_texture_table 0x060ED000 .. sprite_texture_table */
#define TEX_SPRITE_MAX  896   /* sprite_texture_table 0x060EE800 .. tex_vram_addr_table */
#define TEX_FRAMES_MAX  256   /* tex_vram_addr_table 0x060F0400: animation frames */
#define TEX_VRAM_SIZE   0x80000

struct tex_state {
    uint8_t *vram;                 /* VDP1 VRAM image, big-endian, or NULL */
    struct tex_entry model[TEX_MODEL_MAX];
    struct tex_entry sprite[TEX_SPRITE_MAX];
    uint16_t frames[TEX_FRAMES_MAX]; /* VRAM address / 8 of each frame */
    uint16_t frame_size[TEX_FRAMES_MAX]; /* and its CMDSIZE (not in the game's table) */
    unsigned n_model, n_sprite, n_frames;
    uint32_t pix_ofs;              /* GBR_TEX_VRAM_OFS: next pixels */
    uint32_t clut_ofs;             /* GBR_TEX_VRAM_PTR - VDP1_VRAM: next colour table */
    uint16_t fade_target;          /* GBR_FADE_TARGET_COL */
    /* The colour tables written since the stage was loaded: VDP1 VRAM
     * offsets [lo, hi), empty if equal. Whoever mirrors them clears it. */
    uint32_t clut_dirty_lo, clut_dirty_hi;
    const struct gmem *mem;        /* 0NIGHTS, PLTEX (0x00280000), GRD (0x00200000) */
};

/* tex_init_tables: the textures every stage has (the players', the HUD's),
 * from D_06011B94 (models) and D_06012E00 (sprites). */
void tex_boot(struct tex_state *t, uint8_t *vram, const struct gmem *mem, uint16_t fade_target);

/* tex_load_stage (0x0601EBA8): the stage's model (D_06011AEC) and sprite
 * (D_06011B2C) textures, read from mem. */
void tex_load_stage(struct tex_state *t, const struct gmem *mem, uint8_t stage);

/* vdp1_build_fog_cluts (0x0600D530) with its scale at 0xC000, as the game
 * calls it while it plays: count 16-colour tables at src become 8 each, a
 * fog level after another, 3/32 further towards the fade colour each time,
 * at colr * 8 in VDP1 VRAM. */
void tex_fog_cluts(struct tex_state *t, uint16_t colr, uint32_t src, unsigned count);

/* tex_load_list on a list of sublists at a game address, adding to table. */
void tex_load_list(struct tex_state *t, uint32_t list, struct tex_entry *table,
                   unsigned *n, unsigned max);

#endif
