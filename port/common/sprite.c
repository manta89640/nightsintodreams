/* asm/game/060204E4.s and spr_draw_2d/spr_draw_list in asm/game/060464CC.s. */
#include "sprite.h"

#include <string.h>

#include "be.h"

/* A frame is a list of 20-byte parts, ended by a texture id <= 0:
 *   +0 texture id     +2 x, y offset   +6 CMDPMOD
 *   +8 palette mode   +9 CMDCTRL low byte (low nibble = part type)
 *   +10 angle         +12 corners x0, y0, x1, y1 (type 3) */

static inline int16_t s16(const uint8_t *p)
{
    return (int16_t)be16(p);
}

/* spr_set_cmdcolr (0x06020A7C). */
static uint16_t part_cmdcolr(const struct model_render_ctx *ctx,
                             uint16_t cmdpmod, uint8_t pal_mode,
                             uint16_t obj_colr_or_pal, uint16_t tex_colr,
                             int32_t z)
{
    if ((cmdpmod & 8u) == 0u) {
        return obj_colr_or_pal;
    }
    uint16_t fog_ofs = (uint16_t)(poly_calc_fog_level(ctx, z) << 2);
    if (pal_mode == 0u) {
        return (uint16_t)(tex_colr + fog_ofs);
    }
    return (uint16_t)(tex_colr + fog_ofs + (uint16_t)(obj_colr_or_pal << 5));
}

/* Types 2 and 4 (.L060207F6): a distorted sprite whose corners are the next
 * four {x, y, 8.8 scale} entries of quad_pts. Advances *quad_pts. */
static void geom_quad(struct vdp1_cmd *cmd, const uint8_t *part,
                      int16_t sx, int16_t sy, const uint8_t **quad_pts)
{
    int16_t bx = (int16_t)(sx + s16(part + 2));
    int16_t by = (int16_t)(sy + s16(part + 4));
    const uint8_t *q = *quad_pts;
    int16_t *dst[4][2] = {
        { &cmd->xa, &cmd->ya },
        { &cmd->xb, &cmd->yb },
        { &cmd->xc, &cmd->yc },
        { &cmd->xd, &cmd->yd },
    };
    int k;
    for (k = 0; k < 4; k++) {
        int16_t qx = s16(q + 0);
        int16_t qy = s16(q + 2);
        int16_t qs = s16(q + 4);
        q += 6;
        int16_t px = (int16_t)(((uint32_t)((int32_t)qs * (int32_t)qx)) >> 8);
        int16_t py = (int16_t)(((uint32_t)((int32_t)qs * (int32_t)qy)) >> 8);
        *dst[k][0] = (int16_t)(bx + px);
        *dst[k][1] = (int16_t)(by + py);
    }
    *quad_pts = q;
}

/* Type 3 (func_060206A8): a rectangle rotated by the part's angle, scaled,
 * optionally flipped, then rotated by the object's angle. Emitted as a
 * distorted sprite (type 2). */
static void geom_rotated(struct vdp1_cmd *cmd, const uint8_t *part,
                         int16_t sx, int16_t sy,
                         int16_t scale_x, int16_t obj_angle,
                         uint8_t flags_hi)
{
    cmd->ctrl = (uint16_t)((cmd->ctrl & 0xFFF0u) | 2u);

    int16_t part_ang = (int16_t)(-s16(part + 10));
    int16_t obj_ang = (int16_t)(-obj_angle);
    int32_t obj_sin, obj_cos, part_sin, part_cos;
    sh2_sincos_14(obj_ang, &obj_sin, &obj_cos);
    sh2_sincos_fx(part_ang, &part_sin, &part_cos);

    static const uint8_t corner_ofs[4][2] = {
        { 12, 14 }, { 16, 14 }, { 16, 18 }, { 12, 18 }
    };
    int16_t *dst[4][2] = {
        { &cmd->xa, &cmd->ya },
        { &cmd->xb, &cmd->yb },
        { &cmd->xc, &cmd->yc },
        { &cmd->xd, &cmd->yd },
    };
    int16_t ox = s16(part + 2);
    int16_t oy = s16(part + 4);
    int hflip = (flags_hi & 64u) != 0u;

    int k;
    for (k = 0; k < 4; k++) {
        int32_t x = (int32_t)s16(part + corner_ofs[k][0]) << 16;
        int32_t y = (int32_t)s16(part + corner_ofs[k][1]) << 16;
        int32_t rx = sh2_dmuls_hi(part_cos, x) + sh2_dmuls_hi(part_sin, y) + ox;
        int32_t ry = sh2_dmuls_hi(part_cos, y) - sh2_dmuls_hi(part_sin, x) + oy;

        rx = (int16_t)(((uint32_t)((int32_t)scale_x * (int32_t)(int16_t)rx)) >> 8);
        ry = (int16_t)(((uint32_t)((int32_t)scale_x * (int32_t)(int16_t)ry)) >> 8);
        if (hflip) {
            rx = -rx;
        }
        /* The object rotation is 2.14; << 2 then >> 16 drops the fraction. */
        int32_t tx = (int32_t)(int16_t)obj_cos * (int32_t)(int16_t)rx +
                     (int32_t)(int16_t)obj_sin * (int32_t)(int16_t)ry;
        int32_t ty = (int32_t)(int16_t)obj_cos * (int32_t)(int16_t)ry -
                     (int32_t)(int16_t)obj_sin * (int32_t)(int16_t)rx;
        int16_t fx = (int16_t)(((uint32_t)(tx << 2)) >> 16);
        int16_t fy = (int16_t)(((uint32_t)(ty << 2)) >> 16);
        *dst[k][0] = (int16_t)(fx + sx);
        *dst[k][1] = (int16_t)(fy + sy);
    }
}

/* Type 1: a scaled sprite given by its top-left and bottom-right corners.
 * spr_draw_obj (func_06020898) puts the far corner on the last pixel
 * (inclusive = 1); the billboards (func_0602083A) put it one past. */
static void geom_scaled(struct vdp1_cmd *cmd, const uint8_t *part,
                        uint16_t tex_size, int16_t sx, int16_t sy,
                        int16_t scale_x, uint16_t scale_y, int inclusive)
{
    int32_t h = (int32_t)(tex_size & 0xFFu);
    int32_t w = (int32_t)((tex_size >> 8) & 0xFFu) << 3;
    int32_t ox = (int32_t)s16(part + 2);
    int32_t oy = (int32_t)s16(part + 4);
    int32_t x2 = ox + w - inclusive;
    int32_t y2 = oy + h - inclusive;

    int32_t x_lo = (int16_t)(((uint32_t)((int32_t)scale_x * (int32_t)(int16_t)ox)) >> 8);
    int32_t x_hi = (int16_t)(((uint32_t)((int32_t)scale_x * (int32_t)(int16_t)x2)) >> 8);

    /* Y uses scale_y * scale_x, a 16.16 product. */
    uint32_t y_scale = (uint32_t)scale_y * (uint32_t)(uint16_t)scale_x;
    int32_t y_lo = (int16_t)((uint32_t)((int32_t)y_scale * oy) >> 16);
    int32_t y_hi = (int16_t)((uint32_t)((int32_t)y_scale * y2) >> 16);

    cmd->xa = (int16_t)(x_lo + sx);
    cmd->ya = (int16_t)(y_lo + sy);
    cmd->xc = (int16_t)(x_hi + sx);
    cmd->yc = (int16_t)(y_hi + sy);
}

static void draw_parts(struct sprite_ctx *sctx,
                       struct vdp1_zsort_list *zl,
                       const struct sprite_obj *obj,
                       int16_t sx, int16_t sy, int32_t z,
                       int16_t scale_x, uint16_t scale_y,
                       int inclusive)
{
    const uint8_t *frames = obj->frames;
    int16_t frame_ofs = s16(frames + (uint32_t)obj->frame * 2u);
    const uint8_t *part = frames + frame_ofs;
    const uint8_t *quad_pts = obj->quad_pts;

    for (;;) {
        int16_t tex_id = s16(part + 0);
        if (tex_id <= 0) {
            break;
        }
        const struct tex_entry *tex = (sctx->tex_table &&
                                       (uint32_t)(tex_id - 1) < sctx->tex_count)
                                          ? &sctx->tex_table[tex_id - 1]
                                          : NULL;
        struct vdp1_cmd cmd;
        memset(&cmd, 0, sizeof(cmd));
        cmd.srca = tex ? tex->srca : 0;
        cmd.size = tex ? tex->size : 0;

        int8_t ctrl_byte = (int8_t)part[9];
        cmd.ctrl = (uint16_t)(0x1000u | (uint16_t)(int16_t)ctrl_byte);

        switch ((uint32_t)ctrl_byte & 15u) {
        case 0:
            cmd.xa = (int16_t)(sx + s16(part + 2));
            cmd.ya = (int16_t)(sy + s16(part + 4));
            break;
        case 1:
            geom_scaled(&cmd, part, cmd.size, sx, sy, scale_x, scale_y, inclusive);
            break;
        case 2:
            geom_quad(&cmd, part, sx, sy, &quad_pts);
            break;
        case 3:
            geom_rotated(&cmd, part, sx, sy, scale_x,
                         obj->angle, (uint8_t)(obj->flags >> 8));
            break;
        case 4:
            cmd.colr = be16(part + 2);
            geom_quad(&cmd, part, sx, sy, &quad_pts);
            break;
        default:
            break;
        }

        cmd.pmod = be16(part + 6);
        cmd.colr = part_cmdcolr(sctx->mctx, cmd.pmod, part[8],
                                obj->colr_or_pal, tex ? tex->colr : 0, z);
        cmd.grda = obj->gouraud_base;

        vdp1_zsort_insert(zl, &cmd, z);
        part += 20;
    }
}

void sprite_draw_obj(struct sprite_ctx *sctx,
                     struct vdp1_zsort_list *zl,
                     const struct sprite_obj *obj,
                     uint16_t scale_y)
{
    int16_t sx = (int16_t)((uint32_t)obj->x >> 16);
    int16_t sy = (int16_t)((uint32_t)obj->y >> 16);
    draw_parts(sctx, zl, obj, sx, sy, obj->z, obj->scale_x, scale_y, 1);
}

static void draw_billboard(struct sprite_ctx *sctx,
                           const struct mtx_stack *ms,
                           struct vdp1_zsort_list *zl,
                           struct sprite_obj *obj,
                           int16_t base_scale)
{
    struct model_render_ctx *mctx = sctx->mctx;
    const struct mtx34 *m = mtx_top_const(ms);
    int32_t tx = m->m[0][3];
    int32_t ty = m->m[1][3];
    int32_t tz = m->m[2][3];

    int culled = 0;
    if (tz >= mctx->far_clip || tz < 0x00200000) {
        culled = 1;
    } else {
        int32_t x_lim = (sh2_dmuls_hi(0x58000000, tz) * 2) + 0x00800000;
        if (tx > x_lim || tx < -x_lim) {
            culled = 1;
        } else {
            int32_t y_lim = sh2_dmuls_hi(0x7FFFFFFF, tz) + 0x00800000;
            if (ty > y_lim || ty < -y_lim) {
                culled = 1;
            }
        }
    }

    if (culled) {
        mctx->cull_parity ^= 1u;
        uint8_t hi = (uint8_t)(obj->flags >> 8);
        hi = (uint8_t)((hi & 0xFEu) | 0x80u | (mctx->cull_parity & 1u));
        obj->flags = (uint16_t)(((uint16_t)hi << 8) | (obj->flags & 0xFFu));
        return;
    }

    obj->flags &= 0x7FFFu;

    int32_t inv_z = sh2_divu64((int32_t)mctx->focal, 0u, tz);
    int32_t sx = sh2_dmuls_hi(inv_z, tx);
    int32_t inv_z_y = inv_z;
    if (mctx->aspect_mode == 0) {
        inv_z_y = inv_z - (inv_z >> 3);
    } else if (mctx->aspect_mode == 1) {
        inv_z_y = inv_z + (inv_z >> 3);
    }
    int32_t sy = sh2_dmuls_hi(inv_z_y, ty);

    /* Perspective scale as 8.8, applied to the 8.8 base scale. */
    int16_t persp = (int16_t)((uint32_t)inv_z >> 8);
    int16_t scale_x = (int16_t)(((uint32_t)((int32_t)base_scale * (int32_t)persp)) >> 8);

    sx += 176;
    sy += 112;
    sctx->proj_x = sx;
    sctx->proj_y = sy;
    sctx->proj_z = tz;

    draw_parts(sctx, zl, obj, (int16_t)sx, (int16_t)sy, tz, scale_x, 0x0100u, 0);
}

void sprite_draw_billboard(struct sprite_ctx *sctx,
                           const struct mtx_stack *ms,
                           struct vdp1_zsort_list *zl,
                           struct sprite_obj *obj)
{
    draw_billboard(sctx, ms, zl, obj, obj->scale_x);
}

void sprite_draw_billboard_unscaled(struct sprite_ctx *sctx,
                                    const struct mtx_stack *ms,
                                    struct vdp1_zsort_list *zl,
                                    struct sprite_obj *obj)
{
    draw_billboard(sctx, ms, zl, obj, 0x0100);
}

void sprite_draw_2d(struct vdp1_zsort_list *zl,
                    const struct sprite_2d_entry *entry,
                    const struct sprite_2d_desc *desc_table,
                    uint32_t vram_srca_base,
                    int32_t fixed_z)
{
    const struct sprite_2d_desc *desc = &desc_table[entry->desc_idx];
    struct vdp1_cmd cmd;
    memset(&cmd, 0, sizeof(cmd));

    /* swap.b of the sign-extended byte: pal_hi moves to the high byte, and
     * a pal_hi >= 0x80 also sets the low byte to 0xFF. */
    uint32_t pal = (uint32_t)(int32_t)(int8_t)entry->pal_hi;
    uint16_t pal_swapped = (uint16_t)(((pal & 0xFFu) << 8) | ((pal >> 8) & 0xFFu));

    int8_t ctrl = (int8_t)entry->ctrl_lo;
    cmd.ctrl = (uint16_t)(0x1000u | (uint16_t)(int16_t)ctrl);
    cmd.pmod = (uint16_t)(0x0C80u | desc->pmod);
    cmd.colr = (uint16_t)(desc->colr_base + pal_swapped);
    cmd.srca = (uint16_t)(desc->srca_ofs + (uint16_t)vram_srca_base);
    cmd.size = desc->size;
    cmd.xa = entry->x;
    cmd.ya = entry->y;

    vdp1_zsort_insert(zl, &cmd, fixed_z);
}

void sprite_draw_list(struct vdp1_zsort_list *zl,
                      const struct sprite_2d_entry *entries,
                      const struct sprite_2d_desc *desc_table,
                      uint32_t vram_srca_base,
                      int32_t fixed_z)
{
    const struct sprite_2d_entry *e = entries;
    while (e->desc_idx >= 0) {
        sprite_draw_2d(zl, e, desc_table, vram_srca_base, fixed_z);
        e++;
    }
}
