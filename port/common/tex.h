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
#define CHIP_TEX_ID     109   /* D_060EEB60, first chip sprite (1-based) */
#define CHIP_PALETTES   12
#define TEX_VRAM_SIZE   0x80000
#define TEX_CHANGES     16    /* palettes that can change in one picture */

struct tex_gains { uint8_t channel[3][32]; };
void tex_highlight(const uint8_t *palette, uint16_t lit[16], struct tex_gains *gains);

struct tex_state {
    uint8_t *vram;                 /* VDP1 VRAM image, big-endian, or NULL */
    struct tex_entry model[TEX_MODEL_MAX];
    struct tex_entry sprite[TEX_SPRITE_MAX];
    uint16_t frames[TEX_FRAMES_MAX]; /* VRAM address / 8 of each frame */
    uint16_t frame_size[TEX_FRAMES_MAX]; /* and its CMDSIZE (not in the game's table) */
    unsigned n_model, n_sprite, n_frames;
    unsigned boot_models, boot_frames; /* before appending the stage lists */
    uint8_t chip_pal[CHIP_PALETTES][256]; /* 16 colours at eight fog levels, big-endian */
    uint8_t chip_phase;            /* 0..23, two steps per palette */
    uint16_t changed_palette[TEX_CHANGES]; /* CMDCOLR of what tex_set_palette wrote last, */
    uint32_t palette_changes;      /* and how many times it has: the next goes at this % TEX_CHANGES */
    uint32_t palace_shading;       /* last source copied to the palace's Gouraud tables */
    uint32_t pix_ofs;              /* GBR_TEX_VRAM_OFS: next pixels */
    uint32_t clut_ofs;             /* GBR_TEX_VRAM_PTR - VDP1_VRAM: next colour table */
    uint16_t fade_target;          /* GBR_FADE_TARGET_COL */
    const struct gmem *mem;        /* 0NIGHTS, PLTEX (0x00280000), GRD (0x00200000) */
};

/* tex_init_tables: the textures every stage has (the players', the HUD's),
 * from D_06011B94 (models) and D_06012E00 (sprites). */
void tex_boot(struct tex_state *t, uint8_t *vram, const struct gmem *mem, uint16_t fade_target);

/* The dream name loads before PRG* replaces the title screen. */
void tex_load_dream_name(struct tex_state *t, uint8_t stage);

/* func_0603D336: advance the chip palette every fourth game tick. */
void tex_animate_chips(struct tex_state *t, uint32_t tick);

/* vdp1_build_fog_cluts on a model texture's palette, from 16 new colours. */
void tex_set_palette(struct tex_state *t, unsigned model, const uint16_t colours[16]);
/* The same for the colour tables at a CMDCOLR. */
void tex_set_colours(struct tex_state *t, uint16_t colr, const uint16_t colours[16]);

void tex_load_shading(struct tex_state *t, uint8_t stage);
void tex_animate_shading(struct tex_state *t, unsigned tick);
/* The palace's lights: row 0 while it is locked away from no one, then by the mares done. */
void tex_palace_shading(struct tex_state *t, unsigned tick, unsigned row);

/* vdp_rgb555_lerp: t/256 of the way from a to b. */
uint16_t tex_lerp(uint16_t a, uint16_t b, int32_t t);

/* Append the stage overlay's model and sprite textures with RD*P and
 * PCOM mapped in low RAM, before the landscape replaces them. */
void tex_load_stage(struct tex_state *t, uint8_t stage, uint16_t fade_target);

/* tex_load_list on a list of sublists at a game address, adding to table. */
void tex_load_list(struct tex_state *t, uint32_t list, struct tex_entry *table,
                   unsigned *n, unsigned max);

#endif
