/* Exact integer C port of the Saturn 3D model renderer (asm/game/0601F068.s):
 * poly_draw_model (0x0601F434), poly_draw_model_color (0x0601F4A0),
 * poly_set_cmdcolr (0x0601FCB0), and untextured fog (func_0601FCEE).
 */
#ifndef PORT_COMMON_MODEL_H
#define PORT_COMMON_MODEL_H

#include <stdint.h>

#include "mtx.h"
#include "vdp1_cmd.h"

/* 8-byte entry in model_texture_table (0x060ED000) and sprite_texture_table (0x060EE800). */
struct tex_entry {
    uint16_t srca;
    uint16_t size;
    uint16_t colr;
    uint16_t pad;
};

/* 4-byte entry in dyn_texture_slots. */
struct dyn_tex_slot {
    uint16_t tex_id;
    uint16_t ctrl_or;
};

/* Big-endian raw model descriptor matching Saturn memory layout.
 * Note: for poly_draw_model, `points` points directly to vertex 0.
 * For poly_draw_model_color, `points` points to the 12-byte bounding header
 * (s32 radius + 8 bytes pad) followed by vertex 0 at points + 12. */
struct model_raw {
    const uint8_t *points;
    uint32_t num_points;
    const uint8_t *polygons;
    uint32_t num_polygons;
    const uint8_t *attrs;
    const uint8_t *normals; /* optional (NULL if unlit) */
};

/* Subset of object fields read/updated by poly_draw_model[_color]. */
struct model_obj_params {
    int16_t scale_4;        /* obj+4: bounding sphere scale (poly_draw_model_color) */
    int16_t scale_16;       /* obj+16: embedded billboard scale (v0 < 0) */
    uint16_t gouraud_base;  /* obj+28: base CMDGRDA added to attr.gouraud_ofs */
    uint16_t flags_30;      /* obj+30: high byte = culling parity flags (in/out) */
};

/* Global renderer state mirrored from GBR and screen-mode patches. */
struct model_render_ctx {
    int16_t focal;          /* GBR_CAM_FOCAL (default 0x100) */
    int32_t far_clip_obj;   /* GBR_FAR_CLIP_OBJ (default 0x03000000) */
    int32_t far_clip;       /* GBR_FAR_CLIP (default 0x03000000) */
    int16_t fog_near;       /* GBR_FOG_NEAR (default 0x140) */
    int16_t fog_scale;      /* GBR_FOG_SCALE (default 0x555) */
    uint16_t fog_r;         /* GBR_FOG_R (bits 0..4) */
    uint16_t fog_g;         /* GBR_FOG_G (bits 5..9) */
    uint16_t fog_b;         /* GBR_FOG_B (bits 10..14) */
    uint8_t stage;          /* GBR_STAGE (13 and 15 bypass untextured fog) */
    uint8_t aspect_mode;    /* D_060CB001: 0=4:3 (7/8), 1=16:9 (9/8), 2=1:1 */
    uint32_t tick_count;    /* GBR_TICK_COUNT */
    uint16_t cull_parity;   /* GBR_CULL_PARITY (in/out) */
    const struct tex_entry *model_tex_table;
    uint32_t model_tex_count;
    const struct dyn_tex_slot *dyn_tex_slots;
    uint32_t dyn_tex_count;
};

/* Helper: fog level 0..7 from 16.16 Z (mirrors poly_set_cmdcolr / func_0601FCEE). */
uint16_t poly_calc_fog_level(const struct model_render_ctx *ctx, int32_t z);

/* Mirrors poly_set_cmdcolr (0x0601FCB0). */
uint16_t poly_set_cmdcolr(const struct model_render_ctx *ctx,
                          uint16_t cmdpmod, uint16_t tex_colr, int32_t z);

/* Mirrors func_0601FCEE (untextured polygon RGB555 fog blend). */
uint32_t poly_fog_untextured(const struct model_render_ctx *ctx,
                             uint16_t cmdpmod, uint16_t cmdcolr, int32_t z);

/* Mirrors poly_draw_model (0x0601F434), func_0601F428 (with z_bias),
 * and func_0601F42C (reverse_winding != 0). */
void poly_draw_model(struct model_render_ctx *ctx,
                     const struct mtx_stack *ms,
                     struct vdp1_zsort_list *zl,
                     const struct model_obj_params *obj,
                     const struct model_raw *model,
                     int32_t z_bias,
                     int reverse_winding);

/* Mirrors poly_draw_model_color (0x0601F4A0): includes bounding-sphere frustum
 * cull (reading radius at model->points+0 and vertices at model->points+12). */
void poly_draw_model_color(struct model_render_ctx *ctx,
                           const struct mtx_stack *ms,
                           struct vdp1_zsort_list *zl,
                           struct model_obj_params *obj,
                           const struct model_raw *model,
                           int reverse_winding);

#endif
