/* Exact integer C port of asm/game/060204E4.s and spr_draw_2d/spr_draw_list in 060464CC.s. */
#include "sprite.h"

#include <string.h>

static inline uint16_t rd_be16u(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline int16_t rd_be16s(const uint8_t *p)
{
    return (int16_t)rd_be16u(p);
}

/* Mirrors spr_set_cmdcolr (0x06020A7C). */
static uint16_t spr_set_cmdcolr(const struct model_render_ctx *ctx,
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

/* Mirrors .L060207F6: distorted sprite from 4 x 6-byte quad_pts at obj+60. */
static void spr_geom_quad(struct vdp1_cmd *cmd, const uint8_t *part,
                          int16_t sx, int16_t sy, const uint8_t **quad_ptr)
{
    int16_t bx = (int16_t)(sx + rd_be16s(part + 2));
    int16_t by = (int16_t)(sy + rd_be16s(part + 4));
    const uint8_t *q = *quad_ptr;
    int16_t *dst[4][2] = {
        { &cmd->xa, &cmd->ya },
        { &cmd->xb, &cmd->yb },
        { &cmd->xc, &cmd->yc },
        { &cmd->xd, &cmd->yd },
    };
    int k;
    for (k = 0; k < 4; k++) {
        int16_t qx = rd_be16s(q + 0);
        int16_t qy = rd_be16s(q + 2);
        int16_t qs = rd_be16s(q + 4);
        q += 6;
        int16_t px = (int16_t)(((uint32_t)((int32_t)qs * (int32_t)qx)) >> 8);
        int16_t py = (int16_t)(((uint32_t)((int32_t)qs * (int32_t)qy)) >> 8);
        *dst[k][0] = (int16_t)(bx + px);
        *dst[k][1] = (int16_t)(by + py);
    }
    *quad_ptr = q;
}

/* Mirrors func_060206A8: rotated distorted sprite (type 3 -> rewritten to type 2). */
static void spr_geom_rot(struct vdp1_cmd *cmd, const uint8_t *part,
                         int16_t sx, int16_t sy,
                         int16_t spr_scale_x, int16_t obj_angle,
                         uint8_t obj_flags_hi)
{
    cmd->ctrl = (uint16_t)((cmd->ctrl & 0xFFF0u) | 2u);

    int16_t part_ang = (int16_t)(-rd_be16s(part + 10));
    int16_t obj_ang = (int16_t)(-obj_angle);
    int32_t s1, c1, s2, c2;
    sh2_sincos_14(obj_ang, &s1, &c1);
    sh2_sincos_fx(part_ang, &s2, &c2);

    static const uint8_t ofs[4][2] = {
        { 12, 14 }, { 16, 14 }, { 16, 18 }, { 12, 18 }
    };
    int16_t *dst[4][2] = {
        { &cmd->xa, &cmd->ya },
        { &cmd->xb, &cmd->yb },
        { &cmd->xc, &cmd->yc },
        { &cmd->xd, &cmd->yd },
    };
    int16_t ox = rd_be16s(part + 2);
    int16_t oy = rd_be16s(part + 4);
    int hflip = (obj_flags_hi & 64u) != 0u;

    int k;
    for (k = 0; k < 4; k++) {
        int32_t x = (int32_t)rd_be16s(part + ofs[k][0]) << 16;
        int32_t y = (int32_t)rd_be16s(part + ofs[k][1]) << 16;
        int32_t rx = sh2_dmuls_hi(c2, x) + sh2_dmuls_hi(s2, y) + ox;
        int32_t ry = sh2_dmuls_hi(c2, y) - sh2_dmuls_hi(s2, x) + oy;

        rx = (int16_t)(((uint32_t)((int32_t)spr_scale_x * (int32_t)(int16_t)rx)) >> 8);
        ry = (int16_t)(((uint32_t)((int32_t)spr_scale_x * (int32_t)(int16_t)ry)) >> 8);
        if (hflip) {
            rx = -rx;
        }
        int32_t tx = (int32_t)(int16_t)c1 * (int32_t)(int16_t)rx +
                     (int32_t)(int16_t)s1 * (int32_t)(int16_t)ry;
        int32_t ty = (int32_t)(int16_t)c1 * (int32_t)(int16_t)ry -
                     (int32_t)(int16_t)s1 * (int32_t)(int16_t)rx;
        int16_t fx = (int16_t)(((uint32_t)(tx << 2)) >> 16);
        int16_t fy = (int16_t)(((uint32_t)(ty << 2)) >> 16);
        *dst[k][0] = (int16_t)(fx + sx);
        *dst[k][1] = (int16_t)(fy + sy);
    }
}

/* Mirrors func_06020898 (sub1=1, spr_draw_obj) and func_0602083A (sub1=0, billboard). */
static void spr_geom_scaled(struct vdp1_cmd *cmd, const uint8_t *part,
                            uint16_t tex_size, int16_t sx, int16_t sy,
                            int16_t spr_scale_x, uint16_t spr_scale_y, int sub1)
{
    int32_t h = (int32_t)(tex_size & 0xFFu);
    int32_t w = (int32_t)((tex_size >> 8) & 0xFFu) << 3;
    int32_t ox = (int32_t)rd_be16s(part + 2);
    int32_t oy = (int32_t)rd_be16s(part + 4);
    int32_t x2 = ox + w - sub1;
    int32_t y2 = oy + h - sub1;

    int32_t sx_lo = (int16_t)(((uint32_t)((int32_t)spr_scale_x * (int32_t)(int16_t)ox)) >> 8);
    int32_t sx_hi = (int16_t)(((uint32_t)((int32_t)spr_scale_x * (int32_t)(int16_t)x2)) >> 8);

    uint32_t sy_comb = (uint32_t)spr_scale_y * (uint32_t)(uint16_t)spr_scale_x;
    int32_t sy_lo = (int16_t)((uint32_t)((int32_t)sy_comb * oy) >> 16);
    int32_t sy_hi = (int16_t)((uint32_t)((int32_t)sy_comb * y2) >> 16);

    cmd->xa = (int16_t)(sx_lo + sx);
    cmd->ya = (int16_t)(sy_lo + sy);
    cmd->xc = (int16_t)(sx_hi + sx);
    cmd->yc = (int16_t)(sy_hi + sy);
}

static void spr_emit_parts(struct spr_render_ctx *sctx,
                           struct vdp1_zsort_list *zl,
                           const struct spr_obj_params *obj,
                           int16_t sx, int16_t sy, int32_t z,
                           int16_t spr_scale_x, uint16_t spr_scale_y,
                           int scaled_sub1)
{
    const uint8_t *tbl = obj->frame_tbl;
    int16_t fofs = rd_be16s(tbl + (uint32_t)obj->frame_idx * 2u);
    const uint8_t *part = tbl + fofs;
    const uint8_t *quad_ptr = obj->quad_pts;

    for (;;) {
        int16_t tex_id = rd_be16s(part + 0);
        if (tex_id <= 0) {
            break;
        }
        const struct tex_entry *te = (sctx->spr_tex_table &&
                                      (uint32_t)(tex_id - 1) < sctx->spr_tex_count)
                                         ? &sctx->spr_tex_table[tex_id - 1]
                                         : NULL;
        struct vdp1_cmd cmd;
        memset(&cmd, 0, sizeof(cmd));
        cmd.srca = te ? te->srca : 0;
        cmd.size = te ? te->size : 0;

        int8_t ctrl_b = (int8_t)part[9];
        cmd.ctrl = (uint16_t)(0x1000u | (uint16_t)(int16_t)ctrl_b);
        uint32_t kind = (uint32_t)ctrl_b & 15u;

        switch (kind) {
        case 0:
            cmd.xa = (int16_t)(sx + rd_be16s(part + 2));
            cmd.ya = (int16_t)(sy + rd_be16s(part + 4));
            break;
        case 1:
            spr_geom_scaled(&cmd, part, cmd.size, sx, sy,
                            spr_scale_x, spr_scale_y, scaled_sub1);
            break;
        case 2:
            spr_geom_quad(&cmd, part, sx, sy, &quad_ptr);
            break;
        case 3:
            spr_geom_rot(&cmd, part, sx, sy, spr_scale_x,
                         obj->angle, (uint8_t)(obj->flags_30 >> 8));
            break;
        case 4:
            cmd.colr = rd_be16u(part + 2);
            spr_geom_quad(&cmd, part, sx, sy, &quad_ptr);
            break;
        default:
            break;
        }

        cmd.pmod = rd_be16u(part + 6);
        cmd.colr = spr_set_cmdcolr(sctx->mctx, cmd.pmod, part[8],
                                   obj->colr_or_pal, te ? te->colr : 0, z);
        cmd.grda = obj->gouraud_base;

        vdp1_zsort_insert(zl, &cmd, z);
        part += 20;
    }
}

void spr_draw_obj(struct spr_render_ctx *sctx,
                  struct vdp1_zsort_list *zl,
                  const struct spr_obj_params *obj,
                  uint16_t scale_y)
{
    int16_t sx = (int16_t)((uint32_t)obj->x >> 16);
    int16_t sy = (int16_t)((uint32_t)obj->y >> 16);
    spr_emit_parts(sctx, zl, obj, sx, sy, obj->z, obj->scale_x, scale_y, 1);
}

static void spr_draw_billboard_core(struct spr_render_ctx *sctx,
                                    const struct mtx_stack *ms,
                                    struct vdp1_zsort_list *zl,
                                    struct spr_obj_params *obj,
                                    int16_t init_scale_x)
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
        uint8_t b = (uint8_t)(obj->flags_30 >> 8);
        b = (uint8_t)((b & 0xFEu) | 0x80u | (mctx->cull_parity & 1u));
        obj->flags_30 = (uint16_t)(((uint16_t)b << 8) | (obj->flags_30 & 0xFFu));
        return;
    }

    obj->flags_30 &= 0x7FFFu;

    int32_t inv_z = sh2_divu64((int32_t)mctx->focal, 0u, tz);
    int32_t sx = sh2_dmuls_hi(inv_z, tx);
    int32_t inv_z_y = inv_z;
    if (mctx->aspect_mode == 0) {
        inv_z_y = inv_z - (inv_z >> 3);
    } else if (mctx->aspect_mode == 1) {
        inv_z_y = inv_z + (inv_z >> 3);
    }
    int32_t sy = sh2_dmuls_hi(inv_z_y, ty);

    int16_t inv_z_s = (int16_t)((uint32_t)inv_z >> 8);
    int16_t spr_scale_x = (int16_t)(((uint32_t)((int32_t)init_scale_x * (int32_t)inv_z_s)) >> 8);

    sx += 176;
    sy += 112;
    sctx->proj_x = sx;
    sctx->proj_y = sy;
    sctx->proj_z = tz;

    spr_emit_parts(sctx, zl, obj, (int16_t)sx, (int16_t)sy, tz,
                   spr_scale_x, 0x0100u, 0);
}

void spr_draw_billboard(struct spr_render_ctx *sctx,
                        const struct mtx_stack *ms,
                        struct vdp1_zsort_list *zl,
                        struct spr_obj_params *obj)
{
    spr_draw_billboard_core(sctx, ms, zl, obj, obj->scale_x);
}

void spr_draw_billboard_unscaled(struct spr_render_ctx *sctx,
                                 const struct mtx_stack *ms,
                                 struct vdp1_zsort_list *zl,
                                 struct spr_obj_params *obj)
{
    spr_draw_billboard_core(sctx, ms, zl, obj, 0x0100);
}

void spr_draw_2d(struct vdp1_zsort_list *zl,
                 const struct spr_2d_entry *entry,
                 const struct spr_2d_desc *desc_table,
                 uint32_t vram_srca_base,
                 int32_t fixed_z)
{
    const struct spr_2d_desc *d = &desc_table[entry->desc_idx];
    struct vdp1_cmd cmd;
    memset(&cmd, 0, sizeof(cmd));

    /* swap.b on sign-extended byte: low 8 bits move to bits 8..15, bits 8..15 (sign) to 0..7!
     * Wait: in 06047BCC: mov.b @(2,r5), r0; swap.b r0, r6.
     * For pal_hi >= 0x80, sign-extension makes r0 = 0xFFFFFFxx -> swap.b gives 0xFFFFxxFF! */
    uint32_t pal_s = (uint32_t)(int32_t)(int8_t)entry->pal_hi;
    uint16_t pal_swapped = (uint16_t)(((pal_s & 0xFFu) << 8) | ((pal_s >> 8) & 0xFFu));

    int8_t ctrl_s = (int8_t)entry->ctrl_lo;
    cmd.ctrl = (uint16_t)(0x1000u | (uint16_t)(int16_t)ctrl_s);
    cmd.pmod = (uint16_t)(0x0C80u | d->pmod);
    cmd.colr = (uint16_t)(d->colr_base + pal_swapped);
    cmd.srca = (uint16_t)(d->srca_ofs + (uint16_t)vram_srca_base);
    cmd.size = d->size;
    cmd.xa = entry->x;
    cmd.ya = entry->y;

    vdp1_zsort_insert(zl, &cmd, fixed_z);
}

void spr_draw_list(struct vdp1_zsort_list *zl,
                   const struct spr_2d_entry *entries,
                   const struct spr_2d_desc *desc_table,
                   uint32_t vram_srca_base,
                   int32_t fixed_z)
{
    const struct spr_2d_entry *e = entries;
    while (e->desc_idx >= 0) {
        spr_draw_2d(zl, e, desc_table, vram_srca_base, fixed_z);
        e++;
    }
}
