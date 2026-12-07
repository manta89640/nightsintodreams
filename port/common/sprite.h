/* Sprite renderers: spr_draw_obj, spr_draw_billboard[_unscaled]
 * (asm/game/060204E4.s) and spr_draw_2d, spr_draw_list (asm/game/060464CC.s). */
#ifndef PORT_COMMON_SPRITE_H
#define PORT_COMMON_SPRITE_H

#include <stdint.h>

#include "model.h"
#include "mtx.h"
#include "vdp1_cmd.h"

/* The object fields the sprite renderers use. */
struct sprite_obj {
    uint16_t colr_or_pal;    /* obj+18: CMDCOLR if CMDPMOD bit 3 is clear, else a palette bank */
    uint16_t frame;          /* obj+20: index into frames */
    int16_t scale_x;         /* obj+22: 8.8 */
    uint16_t scale_y;        /* obj+24: 8.8 */
    int16_t angle;           /* obj+26: rotation of type 3 parts */
    uint16_t gouraud_base;   /* obj+28: CMDGRDA */
    uint16_t flags;          /* obj+30: bit 14 = H-flip; bits 15 and 8 are cull flags */
    const uint8_t *frames;   /* obj+44: frame offset table, then the frames' parts */
    int32_t x, y, z;         /* obj+48: 16.16 screen position (sprite_draw_obj) */
    const uint8_t *quad_pts; /* obj+60: corners of type 2 and 4 parts */
};

struct sprite_ctx {
    struct model_render_ctx *mctx;     /* focal, fog, aspect and cull state */
    const struct tex_entry *tex_table; /* sprite_texture_table (0x060EE800) */
    uint32_t tex_count;
    int32_t proj_x, proj_y, proj_z;    /* GBR_PROJ_X/Y/Z: last billboard position */
};

/* 8-byte big-endian entry of a 2D sprite list. */
struct sprite_2d_entry {
    int16_t desc_idx;        /* negative ends the list */
    uint8_t pal_hi;          /* added to CMDCOLR as pal_hi << 8 */
    uint8_t ctrl_lo;         /* sign-extended into CMDCTRL */
    int16_t x;
    int16_t y;
};

struct sprite_2d_desc {
    uint16_t colr_base;
    uint16_t pmod;
    uint16_t srca_ofs;
    uint16_t size;
};

/* spr_draw_obj (0x060204EE) uses scale_y = 0x100; func_060204E4 passes its own. */
void sprite_draw_obj(struct sprite_ctx *sctx,
                     struct vdp1_zsort_list *zl,
                     const struct sprite_obj *obj,
                     uint16_t scale_y);

/* spr_draw_billboard (0x06020906): a sprite at the top matrix's position. */
void sprite_draw_billboard(struct sprite_ctx *sctx,
                           const struct mtx_stack *ms,
                           struct vdp1_zsort_list *zl,
                           struct sprite_obj *obj);

/* spr_draw_billboard_unscaled (0x060208FA): ignores obj->scale_x. */
void sprite_draw_billboard_unscaled(struct sprite_ctx *sctx,
                                    const struct mtx_stack *ms,
                                    struct vdp1_zsort_list *zl,
                                    struct sprite_obj *obj);

/* spr_draw_2d (0x06047BCC). */
void sprite_draw_2d(struct vdp1_zsort_list *zl,
                    const struct sprite_2d_entry *entry,
                    const struct sprite_2d_desc *desc_table,
                    uint32_t vram_srca_base,
                    int32_t fixed_z);

/* spr_draw_list (0x06047B44): draws entries until desc_idx < 0. */
void sprite_draw_list(struct vdp1_zsort_list *zl,
                      const struct sprite_2d_entry *entries,
                      const struct sprite_2d_desc *desc_table,
                      uint32_t vram_srca_base,
                      int32_t fixed_z);

#endif
