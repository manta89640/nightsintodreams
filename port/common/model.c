/* Exact integer C port of asm/game/0601F068.s (model pipeline). */
#include "model.h"

#include <string.h>

#define MODEL_MAX_VERTS 2048
#define MODEL_MAX_POLYS 2048

struct poly_vert_proj {
    int32_t z_flags; /* 0 = Z-rejected; >0 = z&~15; <0 = -((z&~15) | outcode) */
    int16_t sx;
    int16_t sy;
};

struct poly_scratch_entry {
    int32_t z;
    uint8_t back_flag; /* 0 = front-facing, non-zero = back-facing (cull_mode > 0) */
    int8_t off_count;  /* r11: starts at -2, +1 per off-screen vertex */
    uint16_t poly_ofs; /* byte offset into model->polygons (8 * poly_index) */
};

static struct poly_vert_proj s_verts[MODEL_MAX_VERTS];
static struct poly_scratch_entry s_scratch[MODEL_MAX_POLYS];

static inline uint16_t rd_be16u(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline int16_t rd_be16s(const uint8_t *p)
{
    return (int16_t)rd_be16u(p);
}

static inline uint32_t rd_be32u(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline int32_t rd_be32s(const uint8_t *p)
{
    return (int32_t)rd_be32u(p);
}

static inline int32_t mac3_xtrct(int32_t a0, int32_t b0,
                                 int32_t a1, int32_t b1,
                                 int32_t a2, int32_t b2)
{
    int64_t acc = (int64_t)a0 * (int64_t)b0 +
                  (int64_t)a1 * (int64_t)b1 +
                  (int64_t)a2 * (int64_t)b2;
    return (int32_t)(acc >> 16);
}

uint16_t poly_calc_fog_level(const struct model_render_ctx *ctx, int32_t z)
{
    int32_t z_int = (int32_t)((uint32_t)z >> 16);
    int32_t dz = z_int - (int32_t)ctx->fog_near;
    if (dz < 0) {
        return 0;
    }
    int32_t prod = (int32_t)(int16_t)dz * (int32_t)ctx->fog_scale;
    int32_t lvl = (int16_t)((uint32_t)prod >> 16);
    if (lvl >= 8) {
        lvl = 7;
    }
    return (uint16_t)lvl;
}

uint16_t poly_set_cmdcolr(const struct model_render_ctx *ctx,
                          uint16_t cmdpmod, uint16_t tex_colr, int32_t z)
{
    if ((cmdpmod & 8u) == 0u) {
        return (uint16_t)(tex_colr & 0x7FFFu);
    }
    uint16_t lvl = poly_calc_fog_level(ctx, z);
    return (uint16_t)(tex_colr + (uint16_t)(lvl << 2));
}

uint32_t poly_fog_untextured(const struct model_render_ctx *ctx,
                             uint16_t cmdpmod, uint16_t cmdcolr, int32_t z)
{
    uint32_t pmod_hi = (uint32_t)cmdpmod << 16;
    if (ctx->stage == 13 || ctx->stage == 15) {
        return pmod_hi | (uint32_t)cmdcolr;
    }
    int32_t z_int = (int32_t)((uint32_t)z >> 16);
    int32_t dz = z_int - (int32_t)ctx->fog_near;
    if (dz < 0) {
        return pmod_hi | (uint32_t)cmdcolr;
    }
    int32_t prod = (int32_t)(int16_t)dz * (int32_t)ctx->fog_scale;
    int32_t lvl = (int16_t)((uint32_t)prod >> 16);
    if (lvl >= 8) {
        lvl = 7;
    }

    int32_t r = (int32_t)(int16_t)cmdcolr & 31;
    int32_t dr = (int32_t)(int16_t)ctx->fog_r - r;
    r = (r + (((int32_t)(int16_t)lvl * (int32_t)(int16_t)dr) >> 3)) & 31;

    int32_t g = (int32_t)(int16_t)cmdcolr & (31 << 5);
    int32_t dg = (int32_t)(int16_t)ctx->fog_g - g;
    g = (g + (((int32_t)(int16_t)lvl * (int32_t)(int16_t)dg) >> 3)) & (31 << 5);

    int32_t b = (int32_t)(int16_t)cmdcolr & (31 << 10);
    int32_t db = (int32_t)(int16_t)ctx->fog_b - b;
    b = (b + (((int32_t)(int16_t)lvl * (int32_t)(int16_t)db) >> 3)) & (31 << 10);

    uint16_t col = (uint16_t)((31u << 15) | (uint32_t)b | (uint32_t)g | (uint32_t)r);
    return pmod_hi | (uint32_t)col;
}

static void poly_draw_core(struct model_render_ctx *ctx,
                           const struct mtx_stack *ms,
                           struct vdp1_zsort_list *zl,
                           const struct model_obj_params *obj,
                           const struct model_raw *model,
                           const uint8_t *verts_ptr,
                           int32_t z_bias,
                           int reverse_winding)
{
    const struct mtx34 *m = mtx_top_const(ms);
    uint32_t npts = model->num_points;
    uint32_t npolys = model->num_polygons;
    if (npts == 0 || npolys == 0 || npts > MODEL_MAX_VERTS || npolys > MODEL_MAX_POLYS) {
        return;
    }

    /* Stage 1: Transform & project all vertices (.L0601F670 .. .L0601F7C8). */
    uint32_t rejected = 0;
    uint32_t i;
    for (i = 0; i < npts; i++) {
        const uint8_t *vp = verts_ptr + i * 12;
        int32_t x = rd_be32s(vp + 0);
        int32_t y = rd_be32s(vp + 4);
        int32_t z = rd_be32s(vp + 8);

        int32_t vx = mac3_xtrct(m->m[0][0], x, m->m[0][1], y, m->m[0][2], z) + m->m[0][3];
        int32_t vy = mac3_xtrct(m->m[1][0], x, m->m[1][1], y, m->m[1][2], z) + m->m[1][3];
        int32_t vz = mac3_xtrct(m->m[2][0], x, m->m[2][1], y, m->m[2][2], z) + m->m[2][3];

        if (vz >= ctx->far_clip || vz < 0x00200000) {
            s_verts[i].z_flags = 0;
            s_verts[i].sx = 0;
            s_verts[i].sy = 0;
            rejected++;
            continue;
        }

        int32_t z_masked = vz & (int32_t)0xFFFFFFF0u;
        int32_t inv_z = sh2_divu64((int32_t)ctx->focal, 0u, z_masked);

        int32_t sx = sh2_dmuls_hi(inv_z, vx);
        int32_t inv_z_y = inv_z;
        if (ctx->aspect_mode == 0) {
            inv_z_y = inv_z - (inv_z >> 3);
        } else if (ctx->aspect_mode == 1) {
            inv_z_y = inv_z + (inv_z >> 3);
        }
        int32_t sy = sh2_dmuls_hi(inv_z_y, vy);

        uint32_t oc = (z_masked >= ctx->far_clip_obj) ? 15u : 0u;

        /* X bounds & clamp (0601F752..0601F77C): note mov #8/#4 overwrites oc! */
        int x_ge = (sx >= 176);
        sx += 176;
        if (x_ge) {
            oc = 8u;
            if (sx >= 1024) {
                sx = 1023;
            }
        }
        if (sx < 0) {
            oc = 4u;
            if (sx <= -1024) {
                sx = -1023;
            }
        }

        /* Y bounds & clamp (0601F77C..0601F7A4): or #2/#1 preserves oc. */
        int y_ge = (sy >= 112);
        sy += 112;
        if (y_ge) {
            oc |= 2u;
            if (sy >= 1024) {
                sy = 1023;
            }
        }
        if (sy < 0) {
            oc |= 1u;
            if (sy <= -1024) {
                sy = -1023;
            }
        }

        s_verts[i].sx = (int16_t)sx;
        s_verts[i].sy = (int16_t)sy;
        if (oc != 0u) {
            s_verts[i].z_flags = -(z_masked | (int32_t)oc);
            rejected++;
        } else {
            s_verts[i].z_flags = z_masked;
        }
    }

    if (rejected == npts) {
        return;
    }

    /* Stage 2: Polygon culling & Z calculation (.L0601F7D8 .. .L0601FAD4). */
    uint32_t scratch_cnt = 0;
    int32_t cur_z = (int32_t)rejected; /* r6 at entry to polygon loop */
    for (i = 0; i < npolys; i++) {
        const uint8_t *pp = model->polygons + i * 8;
        const uint8_t *ap = model->attrs + i * 16;
        int8_t cull_mode = (int8_t)ap[0];
        uint8_t sort_mode = ap[1] & 3u;
        int16_t v0 = rd_be16s(pp + 0);
        int16_t v1 = rd_be16s(pp + 2);
        int16_t v2 = rd_be16s(pp + 4);
        int16_t v3 = rd_be16s(pp + 6);
        int8_t off_cnt = -2;

        /* Embedded scaled billboard: cull_mode < 0 && v0 < 0 (0601F7EE..0601F8B6). */
        if (cull_mode < 0 && v0 < 0) {
            int32_t vz = s_verts[(uint32_t)v1 >> 3].z_flags;
            if (vz == 0) {
                continue;
            }
            if (vz < 0) {
                vz = -vz;
            }
            if (sort_mode != 3u) {
                cur_z = vz;
            }
            s_scratch[scratch_cnt].z = cur_z;
            s_scratch[scratch_cnt].back_flag = 0;
            s_scratch[scratch_cnt].off_count = off_cnt;
            s_scratch[scratch_cnt].poly_ofs = (uint16_t)(i * 8u);
            scratch_cnt++;
            continue;
        }

        uint32_t oc_and = 15u;
        int32_t vz0 = s_verts[(uint32_t)v0 >> 3].z_flags;
        if (vz0 == 0) { continue; }
        if (vz0 < 0) { vz0 = -vz0; off_cnt++; }
        oc_and &= (uint32_t)vz0;
        int16_t x0 = s_verts[(uint32_t)v0 >> 3].sx;
        int16_t y0 = s_verts[(uint32_t)v0 >> 3].sy;

        int32_t vz1 = s_verts[(uint32_t)v1 >> 3].z_flags;
        if (vz1 == 0) { continue; }
        if (vz1 < 0) { vz1 = -vz1; off_cnt++; }
        oc_and &= (uint32_t)vz1;
        int16_t x1 = s_verts[(uint32_t)v1 >> 3].sx;
        int16_t y1 = s_verts[(uint32_t)v1 >> 3].sy;

        int32_t vz3 = s_verts[(uint32_t)v3 >> 3].z_flags;
        if (vz3 == 0) { continue; }
        if (vz3 < 0) { vz3 = -vz3; off_cnt++; }
        oc_and &= (uint32_t)vz3;

        int16_t cross_v_ref;
        int32_t vz2;
        if (v2 < 0) {
            int16_t v2_real = (int16_t)(-v2 - 8);
            vz2 = s_verts[(uint32_t)v2_real >> 3].z_flags;
            x1 = s_verts[(uint32_t)v2_real >> 3].sx;
            y1 = s_verts[(uint32_t)v2_real >> 3].sy;
            cross_v_ref = v3;
        } else {
            vz2 = s_verts[(uint32_t)v2 >> 3].z_flags;
            cross_v_ref = v2;
        }
        if (vz2 == 0) { continue; }
        if (vz2 < 0) { vz2 = -vz2; off_cnt++; }
        oc_and &= (uint32_t)vz2;

        if (sort_mode == 0u) {
            cur_z = (vz0 + vz1 + vz3 + vz2) >> 2;
        } else if (sort_mode == 1u) {
            int32_t mn = 0x7FFFFFFF;
            if (vz0 < mn) mn = vz0;
            if (vz1 < mn) mn = vz1;
            if (vz3 < mn) mn = vz3;
            if (vz2 < mn) mn = vz2;
            cur_z = mn;
        } else if (sort_mode == 2u) {
            int32_t mx = 0;
            if (vz0 >= mx) mx = vz0;
            if (vz1 >= mx) mx = vz1;
            if (vz3 >= mx) mx = vz3;
            if (vz2 >= mx) mx = vz2;
            cur_z = mx;
        }
        /* sort_mode == 3 keeps cur_z unchanged. */

        if ((oc_and & 15u) != 0u) {
            continue;
        }

        uint8_t back_flag = 0;
        if (cull_mode >= 0) {
            int16_t x2 = s_verts[(uint32_t)cross_v_ref >> 3].sx;
            int16_t y2 = s_verts[(uint32_t)cross_v_ref >> 3].sy;
            int32_t dx21 = (int32_t)x2 - (int32_t)x1;
            int32_t dy21 = (int32_t)y2 - (int32_t)y1;
            int32_t dx10 = (int32_t)x1 - (int32_t)x0;
            int32_t dy10 = (int32_t)y1 - (int32_t)y0;
            int32_t cross = (int32_t)(int16_t)dy21 * (int32_t)(int16_t)dx10 -
                            (int32_t)(int16_t)dx21 * (int32_t)(int16_t)dy10;
            int front = reverse_winding ? (cross >= 0) : (cross < 0);
            if (!front) {
                if (cull_mode == 0) {
                    continue;
                }
                back_flag = (uint8_t)(cur_z & 0xFF);
            }
        }

        s_scratch[scratch_cnt].z = cur_z;
        s_scratch[scratch_cnt].back_flag = back_flag;
        s_scratch[scratch_cnt].off_count = off_cnt;
        s_scratch[scratch_cnt].poly_ofs = (uint16_t)(i * 8u);
        scratch_cnt++;
    }

    /* Stage 3: Emit VDP1 commands & Z-sort insert (.L0601FAD4 .. .L0601FCA8). */
    for (i = 0; i < scratch_cnt; i++) {
        int32_t pz = s_scratch[i].z;
        if (pz <= 0) {
            break;
        }
        uint32_t pofs = s_scratch[i].poly_ofs;
        const uint8_t *pp = model->polygons + pofs;
        const uint8_t *ap = model->attrs + (pofs << 1);
        int16_t v0 = rd_be16s(pp + 0);

        struct vdp1_cmd cmd;
        memset(&cmd, 0, sizeof(cmd));

        if (v0 < 0) {
            /* Embedded scaled billboard (.L0601FC10). */
            int32_t num_hi = sh2_dmuls_hi((int32_t)obj->scale_16 << 8,
                                          (int32_t)ctx->focal << 16);
            int32_t inv_z = sh2_divu64(num_hi, 0u, pz);

            int16_t v1 = rd_be16s(pp + 2);
            cmd.xa = s_verts[(uint32_t)v1 >> 3].sx;
            cmd.ya = s_verts[(uint32_t)v1 >> 3].sy;

            uint16_t ctrl = rd_be16u(ap + 10);
            int16_t tex_id = rd_be16s(ap + 2);
            if (tex_id < 0) {
                uint32_t slot = (uint32_t)(-tex_id - 1);
                if (ctx->dyn_tex_slots && slot < ctx->dyn_tex_count) {
                    ctrl |= ctx->dyn_tex_slots[slot].ctrl_or;
                    tex_id = (int16_t)ctx->dyn_tex_slots[slot].tex_id;
                } else {
                    tex_id = 0;
                }
            }
            const struct tex_entry *te = (ctx->model_tex_table && tex_id > 0 &&
                                          (uint32_t)(tex_id - 1) < ctx->model_tex_count)
                                             ? &ctx->model_tex_table[tex_id - 1]
                                             : NULL;
            uint16_t t_srca = te ? te->srca : 0;
            uint16_t t_size = te ? te->size : 0;
            uint16_t t_colr = te ? te->colr : 0;
            cmd.srca = t_srca;
            cmd.size = t_size;

            uint32_t h_px = (uint32_t)t_size & 0xFFu;
            uint32_t w_px = (uint32_t)t_size >> 5;
            cmd.ctrl = (uint16_t)(0x1000u | ctrl);
            cmd.pmod = rd_be16u(ap + 4);
            cmd.colr = poly_set_cmdcolr(ctx, cmd.pmod, t_colr, pz);

            int32_t sw = sh2_dmuls_hi(inv_z, (int32_t)(w_px << 16));
            int32_t sh = sh2_dmuls_hi(inv_z, (int32_t)(h_px << 16));
            uint32_t wh = ((uint32_t)sw << 16) | (uint32_t)sh;
            cmd.xb = (int16_t)(wh >> 16);
            cmd.yb = (int16_t)(wh & 0xFFFFu);
            cmd.grda = (uint16_t)(obj->gouraud_base + rd_be16u(ap + 8));

            vdp1_zsort_insert(zl, &cmd, pz + z_bias);
            continue;
        }

        int16_t v1 = rd_be16s(pp + 2);
        int16_t v2 = rd_be16s(pp + 4);
        int16_t v3 = rd_be16s(pp + 6);
        if (v2 < 0) {
            v2 = (int16_t)(-v2 - 8);
        }
        cmd.xa = s_verts[(uint32_t)v0 >> 3].sx;
        cmd.ya = s_verts[(uint32_t)v0 >> 3].sy;
        cmd.xb = s_verts[(uint32_t)v1 >> 3].sx;
        cmd.yb = s_verts[(uint32_t)v1 >> 3].sy;
        cmd.xc = s_verts[(uint32_t)v2 >> 3].sx;
        cmd.yc = s_verts[(uint32_t)v2 >> 3].sy;
        cmd.xd = s_verts[(uint32_t)v3 >> 3].sx;
        cmd.yd = s_verts[(uint32_t)v3 >> 3].sy;

        int16_t tex_id = rd_be16s(ap + 2);
        int untextured = 0;

        if (tex_id == 0) {
            untextured = 1;
        } else if (tex_id < 0) {
            uint32_t slot = (uint32_t)(-tex_id - 1);
            uint16_t dyn_tid = 0;
            uint16_t dyn_or = 0;
            if (ctx->dyn_tex_slots && slot < ctx->dyn_tex_count) {
                dyn_tid = ctx->dyn_tex_slots[slot].tex_id;
                dyn_or = ctx->dyn_tex_slots[slot].ctrl_or;
            }
            cmd.ctrl = (uint16_t)(0x1000u | dyn_or | rd_be16u(ap + 10));
            if (dyn_tid == 0) {
                untextured = 1;
            } else {
                const struct tex_entry *te = (ctx->model_tex_table &&
                                              (uint32_t)(dyn_tid - 1) < ctx->model_tex_count)
                                                 ? &ctx->model_tex_table[dyn_tid - 1]
                                                 : NULL;
                cmd.srca = te ? te->srca : 0;
                cmd.size = te ? te->size : 0;
                cmd.pmod = rd_be16u(ap + 4);
                cmd.colr = poly_set_cmdcolr(ctx, cmd.pmod, te ? te->colr : 0, pz);
            }
        } else {
            const struct tex_entry *te = (ctx->model_tex_table &&
                                          (uint32_t)(tex_id - 1) < ctx->model_tex_count)
                                             ? &ctx->model_tex_table[tex_id - 1]
                                             : NULL;
            cmd.srca = te ? te->srca : 0;
            cmd.size = te ? te->size : 0;
            uint16_t pmod = rd_be16u(ap + 4);
            if (s_scratch[i].off_count < 0) {
                pmod |= 0x0800u;
            }
            cmd.pmod = pmod;
            cmd.colr = poly_set_cmdcolr(ctx, cmd.pmod, te ? te->colr : 0, pz);
            cmd.ctrl = (uint16_t)(0x1000u | rd_be16u(ap + 10));
        }

        if (untextured) {
            uint32_t pc;
            if (s_scratch[i].back_flag != 0) {
                pc = rd_be32u(ap + 12);
            } else {
                pc = poly_fog_untextured(ctx, rd_be16u(ap + 4), rd_be16u(ap + 6), pz);
            }
            if (s_scratch[i].off_count < 0) {
                pc |= 0x08000000u;
            }
            cmd.pmod = (uint16_t)(pc >> 16);
            cmd.colr = (uint16_t)(pc & 0xFFFFu);
            cmd.ctrl = (uint16_t)(0x1000u | rd_be16u(ap + 10));
        }

        cmd.grda = (uint16_t)(obj->gouraud_base + rd_be16u(ap + 8));
        vdp1_zsort_insert(zl, &cmd, pz + z_bias);
    }
}

void poly_draw_model(struct model_render_ctx *ctx,
                     const struct mtx_stack *ms,
                     struct vdp1_zsort_list *zl,
                     const struct model_obj_params *obj,
                     const struct model_raw *model,
                     int32_t z_bias,
                     int reverse_winding)
{
    poly_draw_core(ctx, ms, zl, obj, model, model->points, z_bias, reverse_winding);
}

void poly_draw_model_color(struct model_render_ctx *ctx,
                           const struct mtx_stack *ms,
                           struct vdp1_zsort_list *zl,
                           struct model_obj_params *obj,
                           const struct model_raw *model,
                           int reverse_winding)
{
    /* Bounding-sphere frustum cull (.L0601F59C .. .L0601F664). */
    int8_t f30 = (int8_t)(obj->flags_30 >> 8);
    if (f30 < 0) {
        if ((f30 & 1) != (int8_t)(((int32_t)ctx->tick_count >> 1) & 1)) {
            return;
        }
        const struct mtx34 *m = mtx_top_const(ms);
        int32_t tx = m->m[0][3];
        int32_t ty = m->m[1][3];
        int32_t tz = m->m[2][3];
        int32_t raw_rad = rd_be32s(model->points);
        int32_t scale = (int32_t)obj->scale_4 << 8;
        int32_t rad = sh2_fxmul(raw_rad, scale);

        int culled = 0;
        if (tz >= ctx->far_clip + rad || tz < 0x00200000 - rad) {
            culled = 1;
        } else {
            int32_t half_z = sh2_fxmul(0x00008000, tz);
            int32_t r_pad = sh2_fxmul(0x00011E39, rad);
            int32_t x_lim = sh2_fxmul(0x00016000, half_z) + r_pad;
            if (tx > x_lim || tx < -x_lim) {
                culled = 1;
            } else {
                static const int32_t y_slope[3] = {
                    0x00010000, 0x0000C71C, 0x0000E000
                };
                uint32_t am = (ctx->aspect_mode < 3u) ? ctx->aspect_mode : 0u;
                int32_t y_lim = sh2_fxmul(y_slope[am], half_z) + r_pad;
                if (ty > y_lim || ty < -y_lim) {
                    culled = 1;
                }
            }
        }
        if (culled) {
            ctx->cull_parity ^= 1u;
            uint8_t b = (uint8_t)f30;
            b = (uint8_t)((b & 0xFEu) | 0x80u | (ctx->cull_parity & 1u));
            obj->flags_30 = (uint16_t)(((uint16_t)b << 8) | (obj->flags_30 & 0xFFu));
            return;
        }
    } else {
        obj->flags_30 &= 0x7FFFu;
    }

    poly_draw_core(ctx, ms, zl, obj, model, model->points + 12, 0, reverse_winding);
}
