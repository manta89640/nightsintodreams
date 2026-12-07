/* Exact integer C port of the Saturn sprite renderers:
 * - spr_draw_obj (0x060204EE), func_060204E4 (custom Y scale)
 * - spr_draw_billboard (0x06020906), spr_draw_billboard_unscaled (0x060208FA)
 * - spr_draw_2d (0x06047BCC), spr_draw_list (0x06047B44)
 */
#ifndef PORT_COMMON_SPRITE_H
#define PORT_COMMON_SPRITE_H

#include <stdint.h>

#include "model.h"
#include "mtx.h"
#include "vdp1_cmd.h"

/* Object fields read/updated by spr_draw_obj and spr_draw_billboard[_unscaled]. */
struct spr_obj_params {
    uint16_t colr_or_pal;     /* obj+18: raw CMDCOLR (pmod&8==0) or palette bank (part[8]!=0) */
    uint16_t frame_idx;       /* obj+20: index into frame_table */
    int16_t scale_x;          /* obj+22: 8.8 X scale (0x100 = 1.0) */
    uint16_t scale_y;         /* obj+24: 8.8 Y scale (used by func_060204E4) */
    int16_t angle;            /* obj+26: 16-bit rotation angle (type 3) */
    uint16_t gouraud_base;    /* obj+28: CMDGRDA */
    uint16_t flags_30;        /* obj+30: bit 14 (0x40 in hi byte) = H-flip; bit 15/8 = cull parity */
    const uint8_t *frame_tbl; /* obj+44: big-endian frame offset table + 20-byte parts */
    int32_t x, y, z;          /* obj+48/52/56: 16.16 screen/world position (spr_draw_obj) */
    const uint8_t *quad_pts;  /* obj+60: optional 4 x 6-byte {s16 x, s16 y, s16 scale} (types 2/4) */
};

/* Global sprite renderer state (shares fog/focal/aspect with model_render_ctx). */
struct spr_render_ctx {
    struct model_render_ctx *mctx;
    const struct tex_entry *spr_tex_table; /* sprite_texture_table (0x060EE800) */
    uint32_t spr_tex_count;
    int32_t proj_x, proj_y, proj_z;        /* GBR_PROJ_X/Y/Z outputs from billboard */
};

/* 8-byte big-endian entry for spr_draw_2d / spr_draw_list (r5). */
struct spr_2d_entry {
    int16_t desc_idx;
    uint8_t pal_hi;
    uint8_t ctrl_lo;
    int16_t x;
    int16_t y;
};

/* 16-byte descriptor table entry for spr_draw_2d (r13 + desc_idx*16). */
struct spr_2d_desc {
    uint16_t colr_base;
    uint16_t pmod;
    uint16_t srca_ofs;
    uint16_t size;
};

/* Mirrors spr_draw_obj (0x060204EE, pass scale_y = 0x0100) and func_060204E4. */
void spr_draw_obj(struct spr_render_ctx *sctx,
                  struct vdp1_zsort_list *zl,
                  const struct spr_obj_params *obj,
                  uint16_t scale_y);

/* Mirrors spr_draw_billboard (0x06020906). */
void spr_draw_billboard(struct spr_render_ctx *sctx,
                        const struct mtx_stack *ms,
                        struct vdp1_zsort_list *zl,
                        struct spr_obj_params *obj);

/* Mirrors spr_draw_billboard_unscaled (0x060208FA). */
void spr_draw_billboard_unscaled(struct spr_render_ctx *sctx,
                                 const struct mtx_stack *ms,
                                 struct vdp1_zsort_list *zl,
                                 struct spr_obj_params *obj);

/* Mirrors spr_draw_2d (0x06047BCC). */
void spr_draw_2d(struct vdp1_zsort_list *zl,
                 const struct spr_2d_entry *entry,
                 const struct spr_2d_desc *desc_table,
                 uint32_t vram_srca_base,
                 int32_t fixed_z);

/* Mirrors spr_draw_list (0x06047B44). */
void spr_draw_list(struct vdp1_zsort_list *zl,
                   const struct spr_2d_entry *entries,
                   const struct spr_2d_desc *desc_table,
                   uint32_t vram_srca_base,
                   int32_t fixed_z);

#endif
