/* 3D model renderer: transforms, culls and projects a model and queues one
 * VDP1 command per polygon (asm/game/0601F068.s). */
#ifndef PORT_COMMON_MODEL_H
#define PORT_COMMON_MODEL_H

#include <stdint.h>

#include "mtx.h"
#include "vdp1_cmd.h"

/* Entry of model_texture_table (0x060ED000) and sprite_texture_table (0x060EE800). */
struct tex_entry {
    uint16_t srca;
    uint16_t size;
    uint16_t colr;
    uint16_t pad;
};

/* Entry of dyn_texture_slots, for polygons with a negative texture id. */
struct dyn_tex_slot {
    uint16_t tex_id;
    uint16_t ctrl_or;
};

/* A model, pointing into big-endian game data (see docs/models.md).
 * For poly_draw_model_color, `points` starts with a 12-byte header
 * (s32 bounding radius + 8 bytes padding) before vertex 0. */
struct model_raw {
    const uint8_t *points;
    uint32_t num_points;
    const uint8_t *polygons;
    uint32_t num_polygons;
    const uint8_t *attrs;
    const uint8_t *normals; /* optional (NULL if unlit) */
};

/* The object fields the model renderer uses. */
struct model_obj_params {
    int16_t radius_scale;        /* obj+4: 8.8 bounding-radius scale */
    int16_t sprite_scale;       /* obj+16: 8.8 scale of sprite polygons */
    uint16_t gouraud_base;  /* obj+28: added to each polygon's CMDGRDA */
    uint16_t cull_flags;      /* obj+30: bits 15 and 8 are cull flags */
};

/* Renderer globals (GBR variables and screen-mode patches). */
struct model_render_ctx {
    int16_t focal;          /* GBR_CAM_FOCAL, usually 0x100 */
    int32_t far_clip_obj;   /* GBR_FAR_CLIP_OBJ, 16.16 */
    int32_t far_clip;       /* GBR_FAR_CLIP, 16.16 */
    int16_t fog_near;       /* GBR_FOG_NEAR, whole units of Z */
    int16_t fog_scale;      /* GBR_FOG_SCALE, fog levels per unit of Z, 0.16 */
    /* Fog colour; each component is already at its RGB555 bit position. */
    uint16_t fog_r;
    uint16_t fog_g;
    uint16_t fog_b;
    uint8_t stage;          /* GBR_STAGE; stages 13 and 15 have no untextured fog */
    uint8_t aspect_mode;    /* D_060CB001: 0 = 4:3, 1 = 16:9, 2 = 1:1 (Y scale 7/8, 9/8, 1) */
    uint32_t tick_count;    /* GBR_TICK_COUNT */
    uint16_t cull_parity;   /* GBR_CULL_PARITY, toggled on every cull */
    const struct tex_entry *model_tex_table;
    uint32_t model_tex_count;
    const struct dyn_tex_slot *dyn_tex_slots;
    uint32_t dyn_tex_count;
    uint16_t min_screen_radius; /* optional (>0): cull distant objects below this projected pixel radius */
};

/* Fog level 0..7 for a 16.16 Z. */
uint16_t poly_calc_fog_level(const struct model_render_ctx *ctx, int32_t z);

/* CMDCOLR for a textured polygon: with fog enabled (CMDPMOD bit 3) it
 * steps through 8 colour tables by fog level. */
uint16_t poly_set_cmdcolr(const struct model_render_ctx *ctx,
                          uint16_t cmdpmod, uint16_t tex_colr, int32_t z);

/* func_0601FCEE: blends an untextured polygon's RGB555 colour toward the fog
 * colour. Returns CMDPMOD << 16 | CMDCOLR. */
uint32_t poly_fog_untextured(const struct model_render_ctx *ctx,
                             uint16_t cmdpmod, uint16_t cmdcolr, int32_t z);

/* poly_draw_model (0x0601F434). z_bias is added to every sort Z
 * (func_0601F428); reverse_winding flips back-face culling (func_0601F42C). */
void poly_draw_model(struct model_render_ctx *ctx,
                     const struct mtx_stack *ms,
                     struct vdp1_zsort_list *zl,
                     const struct model_obj_params *obj,
                     const struct model_raw *model,
                     int32_t z_bias,
                     int reverse_winding);

/* poly_draw_model_color (0x0601F4A0): poly_draw_model plus a bounding-sphere
 * frustum cull, which updates obj->cull_flags and ctx->cull_parity. */
void poly_draw_model_color(struct model_render_ctx *ctx,
                           const struct mtx_stack *ms,
                           struct vdp1_zsort_list *zl,
                           struct model_obj_params *obj,
                           const struct model_raw *model,
                           int reverse_winding);

#endif
