/* asm/game/0601F068.s. Model data layout: docs/models.md. */
#include "model.h"

#include <string.h>

#include "be.h"
#include "hot.h"
#include "recip.h"

#define MODEL_MAX_VERTS 2048
#define MODEL_MAX_POLYS 2048

/* Screen coordinates are offset to the screen centre (176, 112). */
#define SCREEN_CX 176
#define SCREEN_CY 112
#define NEAR_CLIP 0x00200000 /* 16.16 */

/* A projected vertex. z is 0 if the vertex is behind the near plane or past
 * far_clip, Z & ~15 if it is on screen, and -(Z & ~15 | outcode) if not. */
struct proj_vert {
    int32_t z;
    int16_t sx;
    int16_t sy;
};

/* A polygon that survived culling, waiting to be emitted. */
struct visible_poly {
    int32_t z;
    uint8_t back_face;
    int8_t offscreen;  /* -2 + number of off-screen vertices */
    uint16_t poly_ofs; /* byte offset into model->polygons */
};

static struct proj_vert proj_verts[MODEL_MAX_VERTS];
static struct visible_poly visible_polys[MODEL_MAX_POLYS];

/* Polygons refer to vertices by byte offset (index * 8). */
static inline struct proj_vert *vert(int16_t ref)
{
    return &proj_verts[(uint32_t)ref >> 3];
}

static inline int32_t dot3(int32_t a0, int32_t b0,
                           int32_t a1, int32_t b1,
                           int32_t a2, int32_t b2)
{
    int64_t acc = (int64_t)a0 * (int64_t)b0 +
                  (int64_t)a1 * (int64_t)b1 +
                  (int64_t)a2 * (int64_t)b2;
    return (int32_t)(acc >> 16);
}

/* Texture ids are 1-based. */
static const struct tex_entry *find_tex(const struct model_render_ctx *ctx, int id)
{
    if (ctx->model_tex_table && id > 0 && (uint32_t)(id - 1) < ctx->model_tex_count) {
        return &ctx->model_tex_table[id - 1];
    }
    return NULL;
}

/* A negative texture id -n selects dynamic slot n - 1. */
static const struct dyn_tex_slot *find_dyn_slot(const struct model_render_ctx *ctx,
                                                int16_t tex_id)
{
    uint32_t slot = (uint32_t)(-tex_id - 1);
    if (ctx->dyn_tex_slots && slot < ctx->dyn_tex_count) {
        return &ctx->dyn_tex_slots[slot];
    }
    return NULL;
}

PORT_HOT uint16_t poly_calc_fog_level(const struct model_render_ctx *ctx, int32_t z)
{
    int32_t z_int = (int32_t)((uint32_t)z >> 16);
    int32_t dz = z_int - (int32_t)ctx->fog_near;
    if (dz < 0) {
        return 0;
    }
    int32_t prod = (int32_t)(int16_t)dz * (int32_t)ctx->fog_scale;
    int32_t level = (int16_t)((uint32_t)prod >> 16);
    if (level >= 8) {
        level = 7;
    }
    return (uint16_t)level;
}

PORT_HOT uint16_t poly_set_cmdcolr(const struct model_render_ctx *ctx,
                          uint16_t cmdpmod, uint16_t tex_colr, int32_t z)
{
    if ((cmdpmod & 8u) == 0u) {
        return (uint16_t)(tex_colr & 0x7FFFu);
    }
    uint16_t level = poly_calc_fog_level(ctx, z);
    return (uint16_t)(tex_colr + (uint16_t)(level << 2));
}

PORT_HOT uint32_t poly_fog_untextured(const struct model_render_ctx *ctx,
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
    int32_t level = (int16_t)((uint32_t)prod >> 16);
    if (level >= 8) {
        level = 7;
    }

    /* Move each component level/8 of the way toward the fog colour. */
    int32_t r = (int32_t)(int16_t)cmdcolr & 31;
    int32_t dr = (int32_t)(int16_t)ctx->fog_r - r;
    r = (r + (((int32_t)(int16_t)level * (int32_t)(int16_t)dr) >> 3)) & 31;

    int32_t g = (int32_t)(int16_t)cmdcolr & (31 << 5);
    int32_t dg = (int32_t)(int16_t)ctx->fog_g - g;
    g = (g + (((int32_t)(int16_t)level * (int32_t)(int16_t)dg) >> 3)) & (31 << 5);

    int32_t b = (int32_t)(int16_t)cmdcolr & (31 << 10);
    int32_t db = (int32_t)(int16_t)ctx->fog_b - b;
    b = (b + (((int32_t)(int16_t)level * (int32_t)(int16_t)db) >> 3)) & (31 << 10);

    uint16_t col = (uint16_t)(0x8000u | (uint32_t)b | (uint32_t)g | (uint32_t)r);
    return pmod_hi | (uint32_t)col;
}

PORT_HOT static void draw_model(struct model_render_ctx *ctx,
                       const struct mtx_stack *ms,
                       struct vdp1_zsort_list *zl,
                       const struct model_obj_params *obj,
                       const struct model_raw *model,
                       const uint8_t *verts,
                       int32_t z_bias,
                       int reverse_winding)
{
    const struct mtx34 *m = mtx_top_const(ms);
    uint32_t npts = model->num_points;
    uint32_t npolys = model->num_polygons;
    if (npts == 0 || npolys == 0 || npts > MODEL_MAX_VERTS || npolys > MODEL_MAX_POLYS) {
        return;
    }

    /* 1. Transform and project the vertices. */
    uint32_t rejected = 0;
    uint32_t i;
    for (i = 0; i < npts; i++) {
        const uint8_t *vp = verts + i * 12;
        int32_t x = (int32_t)be32(vp + 0);
        int32_t y = (int32_t)be32(vp + 4);
        int32_t z = (int32_t)be32(vp + 8);

        int32_t vz = dot3(m->m[2][0], x, m->m[2][1], y, m->m[2][2], z) + m->m[2][3];

        struct proj_vert *pv = &proj_verts[i];
        if (vz >= ctx->far_clip || vz < NEAR_CLIP) {
            pv->z = 0;
            pv->sx = 0;
            pv->sy = 0;
            rejected++;
            continue;
        }

        int32_t z_masked = vz & (int32_t)0xFFFFFFF0u;
        /* NEAR_CLIP keeps the masked depth in recip40's exact range. */
        int32_t inv_z = ctx->focal == 0x100 ? (int32_t)recip40((uint32_t)z_masked)
                                            : math_div64(ctx->focal, 0u, z_masked);
        int32_t vx = dot3(m->m[0][0], x, m->m[0][1], y, m->m[0][2], z) + m->m[0][3];
        int32_t vy = dot3(m->m[1][0], x, m->m[1][1], y, m->m[1][2], z) + m->m[1][3];

        int32_t sx = math_mul_hi(inv_z, vx);
        int32_t inv_z_y = inv_z;
        if (ctx->aspect_mode == 0) {
            inv_z_y = inv_z - (inv_z >> 3);
        } else if (ctx->aspect_mode == 1) {
            inv_z_y = inv_z + (inv_z >> 3);
        }
        int32_t sy = math_mul_hi(inv_z_y, vy);

        /* Outcode: 8 right, 4 left, 2 below, 1 above; 15 past far_clip_obj.
         * The X tests overwrite the outcode rather than OR into it, so an
         * off-screen X drops the far bits. */
        uint32_t outcode = (z_masked >= ctx->far_clip_obj) ? 15u : 0u;

        int right = (sx >= SCREEN_CX);
        sx += SCREEN_CX;
        if (right) {
            outcode = 8u;
            if (sx >= 1024) {
                sx = 1023;
            }
        }
        if (sx < 0) {
            outcode = 4u;
            if (sx <= -1024) {
                sx = -1023;
            }
        }

        int below = (sy >= SCREEN_CY);
        sy += SCREEN_CY;
        if (below) {
            outcode |= 2u;
            if (sy >= 1024) {
                sy = 1023;
            }
        }
        if (sy < 0) {
            outcode |= 1u;
            if (sy <= -1024) {
                sy = -1023;
            }
        }

        pv->sx = (int16_t)sx;
        pv->sy = (int16_t)sy;
        if (outcode != 0u) {
            pv->z = -(z_masked | (int32_t)outcode);
            rejected++;
        } else {
            pv->z = z_masked;
        }
    }

    if (rejected == npts) {
        return;
    }

    /* 2. Cull polygons and pick each one's sort Z. */
    uint32_t nvisible = 0;
    /* Sort mode 3 reuses the previous polygon's Z. For the first polygon that
     * is the rejected-vertex count, left over in the register. */
    int32_t sort_z = (int32_t)rejected;
    for (i = 0; i < npolys; i++) {
        const uint8_t *poly = model->polygons + i * 8;
        const uint8_t *attr = model->attrs + i * 16;
        int8_t cull_mode = (int8_t)attr[0];
        uint8_t sort_mode = attr[1] & 3u;
        int16_t v0 = (int16_t)be16(poly + 0);
        int16_t v1 = (int16_t)be16(poly + 2);
        int16_t v2 = (int16_t)be16(poly + 4);
        int16_t v3 = (int16_t)be16(poly + 6);
        int8_t offscreen = -2;

        /* Sprite polygon: a scaled sprite centred on vertex v1. */
        if (cull_mode < 0 && v0 < 0) {
            int32_t vz = vert(v1)->z;
            if (vz == 0) {
                continue;
            }
            if (vz < 0) {
                vz = -vz;
            }
            if (sort_mode != 3u) {
                sort_z = vz;
            }
            visible_polys[nvisible].z = sort_z;
            visible_polys[nvisible].back_face = 0;
            visible_polys[nvisible].offscreen = offscreen;
            visible_polys[nvisible].poly_ofs = (uint16_t)(i * 8u);
            nvisible++;
            continue;
        }

        /* After negation, the low 4 bits of each Z are its outcode. */
        uint32_t outcode_and = 15u;
        int32_t vz0 = vert(v0)->z;
        if (vz0 == 0) { continue; }
        if (vz0 < 0) { vz0 = -vz0; offscreen++; }
        outcode_and &= (uint32_t)vz0;
        int16_t x0 = vert(v0)->sx;
        int16_t y0 = vert(v0)->sy;

        int32_t vz1 = vert(v1)->z;
        if (vz1 == 0) { continue; }
        if (vz1 < 0) { vz1 = -vz1; offscreen++; }
        outcode_and &= (uint32_t)vz1;
        int16_t x1 = vert(v1)->sx;
        int16_t y1 = vert(v1)->sy;

        int32_t vz3 = vert(v3)->z;
        if (vz3 == 0) { continue; }
        if (vz3 < 0) { vz3 = -vz3; offscreen++; }
        outcode_and &= (uint32_t)vz3;

        /* A negative v2 stores -(v2 + 8); the winding test then uses
         * v0, v2, v3 instead of v0, v1, v2. */
        int16_t winding_ref;
        int32_t vz2;
        if (v2 < 0) {
            int16_t v2_ref = (int16_t)(-v2 - 8);
            vz2 = vert(v2_ref)->z;
            x1 = vert(v2_ref)->sx;
            y1 = vert(v2_ref)->sy;
            winding_ref = v3;
        } else {
            vz2 = vert(v2)->z;
            winding_ref = v2;
        }
        if (vz2 == 0) { continue; }
        if (vz2 < 0) { vz2 = -vz2; offscreen++; }
        outcode_and &= (uint32_t)vz2;

        if (sort_mode == 0u) {
            sort_z = (vz0 + vz1 + vz3 + vz2) >> 2;
        } else if (sort_mode == 1u) {
            int32_t mn = 0x7FFFFFFF;
            if (vz0 < mn) mn = vz0;
            if (vz1 < mn) mn = vz1;
            if (vz3 < mn) mn = vz3;
            if (vz2 < mn) mn = vz2;
            sort_z = mn;
        } else if (sort_mode == 2u) {
            int32_t mx = 0;
            if (vz0 >= mx) mx = vz0;
            if (vz1 >= mx) mx = vz1;
            if (vz3 >= mx) mx = vz3;
            if (vz2 >= mx) mx = vz2;
            sort_z = mx;
        }

        /* All vertices outside the same screen edge. */
        if ((outcode_and & 15u) != 0u) {
            continue;
        }

        uint8_t back_face = 0;
        if (cull_mode >= 0) {
            int16_t x2 = vert(winding_ref)->sx;
            int16_t y2 = vert(winding_ref)->sy;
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
                /* The original stores the low byte of Z as the flag, so a
                 * back face whose Z has a zero low byte counts as a front. */
                back_face = (uint8_t)(sort_z & 0xFF);
            }
        }

        visible_polys[nvisible].z = sort_z;
        visible_polys[nvisible].back_face = back_face;
        visible_polys[nvisible].offscreen = offscreen;
        visible_polys[nvisible].poly_ofs = (uint16_t)(i * 8u);
        nvisible++;
    }

    /* 3. Build the VDP1 commands and insert them into the Z-sort list. */
    for (i = 0; i < nvisible; i++) {
        const struct visible_poly *vis = &visible_polys[i];
        int32_t z = vis->z;
        if (z <= 0) {
            break;
        }
        const uint8_t *poly = model->polygons + vis->poly_ofs;
        const uint8_t *attr = model->attrs + ((uint32_t)vis->poly_ofs << 1);
        int16_t v0 = (int16_t)be16(poly + 0);

        struct vdp1_cmd cmd;
        memset(&cmd, 0, sizeof(cmd));

        if (v0 < 0) {
            /* Sprite polygon: the texture size scaled by obj->sprite_scale and
             * perspective. */
            int32_t focal_scale = math_mul_hi((int32_t)obj->sprite_scale << 8,
                                               (int32_t)ctx->focal << 16);
            int32_t inv_z = math_div64(focal_scale, 0u, z);

            int16_t v1 = (int16_t)be16(poly + 2);
            cmd.xa = vert(v1)->sx;
            cmd.ya = vert(v1)->sy;

            uint16_t ctrl = be16(attr + 10);
            int16_t tex_id = (int16_t)be16(attr + 2);
            if (tex_id < 0) {
                const struct dyn_tex_slot *slot = find_dyn_slot(ctx, tex_id);
                if (slot) {
                    ctrl |= slot->ctrl_or;
                    tex_id = (int16_t)slot->tex_id;
                } else {
                    tex_id = 0;
                }
            }
            const struct tex_entry *tex = find_tex(ctx, tex_id);
            uint16_t tex_size = tex ? tex->size : 0;
            cmd.srca = tex ? tex->srca : 0;
            cmd.size = tex_size;

            /* The original computes the width as size >> 5, so the top 3
             * bits of the height leak into it. */
            uint32_t tex_h = (uint32_t)tex_size & 0xFFu;
            uint32_t tex_w = (uint32_t)tex_size >> 5;
            cmd.ctrl = (uint16_t)(0x1000u | ctrl);
            cmd.pmod = be16(attr + 4) ^ obj->pmod_flip;
            cmd.colr = poly_set_cmdcolr(ctx, cmd.pmod, tex ? tex->colr : 0, z);

            cmd.xb = (int16_t)math_mul_hi(inv_z, (int32_t)(tex_w << 16));
            cmd.yb = (int16_t)math_mul_hi(inv_z, (int32_t)(tex_h << 16));
            cmd.grda = (uint16_t)(obj->gouraud_base + be16(attr + 8));

            vdp1_zsort_insert(zl, &cmd, z + z_bias);
            continue;
        }

        int16_t v1 = (int16_t)be16(poly + 2);
        int16_t v2 = (int16_t)be16(poly + 4);
        int16_t v3 = (int16_t)be16(poly + 6);
        if (v2 < 0) {
            v2 = (int16_t)(-v2 - 8);
        }
        cmd.xa = vert(v0)->sx;
        cmd.ya = vert(v0)->sy;
        cmd.xb = vert(v1)->sx;
        cmd.yb = vert(v1)->sy;
        cmd.xc = vert(v2)->sx;
        cmd.yc = vert(v2)->sy;
        cmd.xd = vert(v3)->sx;
        cmd.yd = vert(v3)->sy;

        int16_t tex_id = (int16_t)be16(attr + 2);
        int untextured = 0;

        if (tex_id == 0) {
            untextured = 1;
        } else if (tex_id < 0) {
            const struct dyn_tex_slot *slot = find_dyn_slot(ctx, tex_id);
            uint16_t dyn_id = slot ? slot->tex_id : 0;
            uint16_t dyn_ctrl = slot ? slot->ctrl_or : 0;
            cmd.ctrl = (uint16_t)(0x1000u | dyn_ctrl | be16(attr + 10));
            if (dyn_id == 0) {
                untextured = 1;
            } else {
                const struct tex_entry *tex = find_tex(ctx, dyn_id);
                cmd.srca = tex ? tex->srca : 0;
                cmd.size = tex ? tex->size : 0;
                cmd.pmod = be16(attr + 4) ^ obj->pmod_flip;
                cmd.colr = poly_set_cmdcolr(ctx, cmd.pmod, tex ? tex->colr : 0, z);
            }
        } else {
            const struct tex_entry *tex = find_tex(ctx, tex_id);
            cmd.srca = tex ? tex->srca : 0;
            cmd.size = tex ? tex->size : 0;
            uint16_t pmod = be16(attr + 4);
            /* Fewer than two vertices off screen: disable VDP1 pre-clipping. */
            if (vis->offscreen < 0) {
                pmod |= 0x0800u;
            }
            cmd.pmod = pmod;
            cmd.colr = poly_set_cmdcolr(ctx, cmd.pmod, tex ? tex->colr : 0, z);
            cmd.ctrl = (uint16_t)(0x1000u | be16(attr + 10));
        }

        if (untextured) {
            /* pmod << 16 | colr; back faces use the alternate pair at attr+12. */
            uint32_t pmod_colr;
            if (vis->back_face != 0) {
                pmod_colr = be32(attr + 12);
            } else {
                pmod_colr = poly_fog_untextured(ctx, be16(attr + 4), be16(attr + 6), z);
            }
            if (vis->offscreen < 0) {
                pmod_colr |= 0x08000000u;
            }
            cmd.pmod = (uint16_t)(pmod_colr >> 16);
            cmd.colr = (uint16_t)(pmod_colr & 0xFFFFu);
            cmd.ctrl = (uint16_t)(0x1000u | be16(attr + 10));
        }

        cmd.grda = (uint16_t)(obj->gouraud_base + be16(attr + 8));
        vdp1_zsort_insert(zl, &cmd, z + z_bias);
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
    draw_model(ctx, ms, zl, obj, model, model->points, z_bias, reverse_winding);
}

void poly_draw_model_color(struct model_render_ctx *ctx,
                           const struct mtx_stack *ms,
                           struct vdp1_zsort_list *zl,
                           struct model_obj_params *obj,
                           const struct model_raw *model,
                           int reverse_winding)
{
    /* Bounding-sphere cull; docs/models.md describes the obj+30 flags. */
    int8_t cull_flags = (int8_t)(obj->cull_flags >> 8);
    if (cull_flags < 0) {
        if ((cull_flags & 1) != (int8_t)(((int32_t)ctx->tick_count >> 1) & 1)) {
            return;
        }
        const struct mtx34 *m = mtx_top_const(ms);
        int32_t tx = m->m[0][3];
        int32_t ty = m->m[1][3];
        int32_t tz = m->m[2][3];
        int32_t radius = math_fxmul((int32_t)be32(model->points),
                                   (int32_t)obj->radius_scale << 8);

        int culled = 0;
        if (tz >= ctx->far_clip + radius || tz < NEAR_CLIP - radius) {
            culled = 1;
        } else {
            int32_t half_z = math_fxmul(0x00008000, tz);
            int32_t r_pad = math_fxmul(0x00011E39, radius);
            int32_t x_lim = math_fxmul(0x00016000, half_z) + r_pad;
            if (tx > x_lim || tx < -x_lim) {
                culled = 1;
            } else {
                static const int32_t y_slope[3] = {
                    0x00010000, 0x0000C71C, 0x0000E000
                };
                uint32_t aspect = (ctx->aspect_mode < 3u) ? ctx->aspect_mode : 0u;
                int32_t y_lim = math_fxmul(y_slope[aspect], half_z) + r_pad;
                if (ty > y_lim || ty < -y_lim) {
                    culled = 1;
                }
            }
        }
        if (culled) {
            ctx->cull_parity ^= 1u;
            uint8_t hi = (uint8_t)cull_flags;
            hi = (uint8_t)((hi & 0xFEu) | 0x80u | (ctx->cull_parity & 1u));
            obj->cull_flags = (uint16_t)(((uint16_t)hi << 8) | (obj->cull_flags & 0xFFu));
            return;
        }
    } else {
        obj->cull_flags &= 0x7FFFu;
    }

    draw_model(ctx, ms, zl, obj, model, model->points + 12, 0, reverse_winding);
}
