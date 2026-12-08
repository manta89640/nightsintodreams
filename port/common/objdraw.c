/* poly_draw_model and spr_draw_billboard as the object handlers call them
 * (asm/game/0601F068.s, 060204E4.s). */
#include "objdraw.h"

#include "be.h"

int objdraw_model_at(const struct gmem *mem, uint32_t addr, int with_radius, struct model_raw *out)
{
    const uint8_t *h = gmem_at(mem, addr, 24);
    if (!h) {
        return 0;
    }
    out->num_points = be32(h + 4);
    out->num_polygons = be32(h + 12);
    out->points = gmem_at(mem, be32(h + 0), out->num_points * 12u + (with_radius ? 12u : 0u));
    out->polygons = gmem_at(mem, be32(h + 8), out->num_polygons * 8u);
    out->attrs = gmem_at(mem, be32(h + 16), out->num_polygons * 16u);
    out->normals = gmem_at(mem, be32(h + 20), out->num_points * 12u);
    return out->points && out->polygons && out->attrs;
}

static struct model_obj_params params(const struct obj_body *b)
{
    struct model_obj_params p = {
        .radius_scale = (int16_t)(b->work0[4] << 8 | b->work0[5]),
        .sprite_scale = b->work16,
        .gouraud_base = b->gouraud,
        .cull_flags = (uint16_t)(b->draw_flags << 8 | (uint8_t)b->course),
    };
    return p;
}

void objdraw_model(struct player_draw_target *t, const struct gmem *mem,
                   const struct mtx_stack *ms, const struct obj_body *b, uint32_t addr)
{
    struct model_raw m;
    if (!t || !objdraw_model_at(mem, addr, 0, &m)) {
        return;
    }
    struct model_obj_params p = params(b);
    poly_draw_model(t->ctx, ms, t->zl, &p, &m, 0, 0);
}

void objdraw_model_color(struct player_draw_target *t, const struct gmem *mem,
                         const struct mtx_stack *ms, struct obj_body *b, uint32_t addr)
{
    struct model_raw m;
    if (!t || !objdraw_model_at(mem, addr, 1, &m)) {
        return;
    }
    struct model_obj_params p = params(b);
    poly_draw_model_color(t->ctx, ms, t->zl, &p, &m, 0);
    b->draw_flags = (uint8_t)(p.cull_flags >> 8);
}

void objdraw_billboard(struct player_draw_target *t, const struct gmem *mem,
                       const struct mtx_stack *ms, struct obj_body *b, int unscaled)
{
    if (!t || !t->sctx) {
        return;
    }
    struct sprite_obj s = {
        .colr_or_pal = b->color,
        .frame = (uint16_t)b->frame,
        .scale_x = b->rot_x,
        .scale_y = (uint16_t)b->rot_y,
        .angle = b->rot_z,
        .gouraud_base = b->gouraud,
        .flags = (uint16_t)(b->draw_flags << 8 | (uint8_t)b->course),
        .frames = gmem_at(mem, b->gfx, 2),
        .x = b->x, .y = b->y, .z = b->z,
        .quad_pts = gmem_at(mem, (uint32_t)b->course_pos, 6),
    };
    if (!s.frames) {
        return;
    }
    if (unscaled) {
        sprite_draw_billboard_unscaled(t->sctx, ms, t->zl, &s);
    } else {
        sprite_draw_billboard(t->sctx, ms, t->zl, &s);
    }
    b->draw_flags = (uint8_t)(s.flags >> 8);
}

void objdraw_billboard_at(struct player_draw_target *t, const struct gmem *mem,
                          struct mtx_stack *ms, struct obj_body *b, int unscaled)
{
    mtx_push(ms);
    mtx_translate(ms, b->x, b->y, b->z);
    objdraw_billboard(t, mem, ms, b, unscaled);
    mtx_pop(ms);
}
