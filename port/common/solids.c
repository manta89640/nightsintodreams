/* Things to stand on and bump into: placed models, the overlays' solid props and the
 * boxes nothing is drawn for (asm/game/0603CF3C.s, 06043CDE.s, 060444B0.s). */
#include "stage_internal.h"

#include <string.h>

#include "be.h"
#include "live.h"

#define UNIT_SCALE 0x10000

/* func_06043DB2: NiGHTS against a solid: r is what solid_collide gave and hit the faces.
 * Clear of it, NiGHTS' place is kept in (vx, vy); against it, NiGHTS goes back there and
 * is turned round. */
void nights_solid_bounce(struct stage_play *sp, struct obj_node *obj, int r, int hit)
{
    struct obj_node *pl = sp->pl_obj;
    if (r < 0) {
        obj->b.vx = pl->b.course_pos;
        obj->b.vy = pl->b.y;
        return;
    }
    if (!(hit & 6) || (hit & 2) || (uint16_t)(pl->b.rot_z + 0x4000) > 0x8000u) {
        int16_t angle = (int16_t)(-w0_s16(pl, 4) + (hit & 6 ? 0x8000 : 0));
        w0_set16(pl, 4, angle);
        pl->b.rot_z = angle;
        sp->pl.inertia_ang = angle;
        sp->pl.pitch_ang = angle;
        if (sp->pl.head_height)
            sp->pl.thrust = (int32_t)((uint32_t)sp->pl.thrust >> 1);
    }
    pl->b.y = obj->b.vy;
    pl->b.course_pos = obj->b.vx;
}

/* The player against a prop's shapes: the child always, NiGHTS if the prop says so. */
void prop_contact(struct stage_play *sp, struct obj_node *obj, uint32_t shapes, int32_t scale,
                  int16_t rot_y, int16_t rot_z, int stops_nights)
{
    const struct obj_body *b = &obj->b;
    int child = sp->pl_obj->b.work0[6] != 0;
    if (!child && !stops_nights)
        return;
    int hit = 0;
    int r = solid_collide(sp, obj, shapes, scale, b->x, b->y, b->z, 4, rot_y, rot_z, &hit);
    if (!child)
        nights_solid_bounce(sp, obj, r, hit);
}

/* ---- Placed models (0x0603CF3C, 0x0603CF50, 0x0603D000) ----
 * work0[0] is up to four turns, two bits each, lowest first; +2 their step; +4 the scale,
 * 8.8; gfx the model and work64 its shapes. */

static void placed_model_draw(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    if (!sp->gs.draw_pass)
        return;
    int16_t *angles[] = { NULL, &b->rot_x, &b->rot_y, &b->rot_z };
    int32_t scale = w0_s16(obj, 4) * 256;
    int draws = stage_drawing(sp);
    if (draws) {
        mtx_push(&sp->ms);
        mtx_translate(&sp->ms, b->x, b->y, b->z);
        mtx_scale(&sp->ms, scale, scale, scale);
    }
    for (unsigned turns = b->work0[0]; turns; turns >>= 2) {
        int16_t *angle = angles[turns & 3];
        if (!angle)
            continue;
        *angle = (int16_t)(*angle + w0_s16(obj, 2));
        if (!draws)
            continue;
        if (angle == &b->rot_x) mtx_rot_x(&sp->ms, *angle);
        if (angle == &b->rot_y) mtx_rot_y(&sp->ms, *angle);
        if (angle == &b->rot_z) mtx_rot_z(&sp->ms, *angle);
    }
    if (draws) {
        stage_draw_model(sp, b->gfx, w0_s16(obj, 4), b->gouraud);
        mtx_pop(&sp->ms);
    }
}

/* 0x0603CF6C */
static void placed_model_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (!spawn_check_despawn(&sp->spawn, sys, obj))
        placed_model_draw(sp, obj);
}

/* 0x0603D014: only the child is stopped. */
static void placed_solid_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    const struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    uint32_t shapes = (uint32_t)b->work64;      /* the faces that count, then as usual */
    const uint8_t *faces = stage_mem(sp, shapes, 4);
    if (!sp->gs.freeze && sp->pl_obj->b.work0[6] && faces) {
        int16_t yaw = (int16_t)(b->rot_y + (shapes == 0x06041F8Cu ? 0xC000 : 0));
        solid_collide(sp, obj, shapes + 4, w0_s16(obj, 4) * 256, b->x, b->y, b->z,
                      (int32_t)be32(faces), yaw, b->rot_z, NULL);
    }
    placed_model_draw(sp, obj);
}

/* 0x06041A3C: one that hums. */
static void humming_solid_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    static const struct near_sound hum = { .range = 0xC0, .ticks = 110, .loudest = 127, .voice = 3,
                                           .ctl = 6, .bank = 3, .song = 13 };
    sfx_near(user, &obj->b, &hum);
    placed_solid_handler(sys, obj, user);
}

static void placed_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    w0_set16(obj, 6, w0_s16(obj, 4));
    if (obj->handler_id == 0x0603CF50u) {
        const uint8_t *model = stage_mem(user, obj->b.gfx, 4);
        if (!model)
            model = gmem_at(&((struct stage_play *)user)->mem, obj->b.gfx, 4);
        obj->b.gfx = model ? be32(model) : 0;
    }
    int solid = obj->handler_id == 0x0603D000u;
    obj->handler = solid ? placed_solid_handler : placed_model_handler;
    obj->handler_id = solid ? 0x0603D014u : 0x0603CF6Cu;
}

/* ---- The overlays' props ----
 * Each has an init of its own that gives the model (at +16: work16 and color) and the
 * shapes (at work0+8) to one of these. rot_x set stops NiGHTS too. */

static uint32_t prop_model(const struct obj_body *b)
{
    return (uint32_t)(uint16_t)b->work16 << 16 | b->color;
}

static void prop_draw(struct stage_play *sp, const struct obj_node *obj, int scale)
{
    const struct obj_body *b = &obj->b;
    if (!stage_drawing(sp))
        return;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    if (scale != 256)
        mtx_scale(&sp->ms, scale * 256, scale * 256, scale * 256);
    mtx_rot_y(&sp->ms, b->rot_y);
    if (b->rot_z)
        mtx_rot_z(&sp->ms, b->rot_z);
    stage_draw_model(sp, prop_model(b), scale, b->gouraud);
    mtx_pop(&sp->ms);
}

/* 0x06043CDE */
static void prop_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    const struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    prop_contact(sp, obj, (uint32_t)w0_s32(obj, 8), UNIT_SCALE, b->rot_y, b->rot_z, b->rot_x != 0);
    prop_draw(sp, obj, 256);
}

/* 0x06043E0C: with a scale at work0+4, 8.8. */
static void scaled_prop_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    const struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    int scale = w0_s16(obj, 4);
    prop_contact(sp, obj, (uint32_t)w0_s32(obj, 8), scale * 256, b->rot_y, b->rot_z, b->rot_x != 0);
    prop_draw(sp, obj, scale);
}

/* 0x060443B8: goes up and down: work0+0 its phase, +2 the phase's step, +4 its height,
 * frame how far, whole units. */
static void floating_prop_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    prop_contact(sp, obj, (uint32_t)w0_s32(obj, 8), UNIT_SCALE, b->rot_y, b->rot_z, b->rot_x != 0);
    if (sp->gs.draw_pass) {
        prop_draw(sp, obj, 256);
        return;
    }
    int32_t s, c;
    int16_t phase = (int16_t)(w0_s16(obj, 0) + w0_s16(obj, 2));
    w0_set16(obj, 0, phase);
    math_sincos((uint32_t)phase, &s, &c);
    b->y = w0_s32(obj, 4) + s * b->frame;
}

/* PRG6P 0x060BB4D2, 0x060BB518: the canyon's rails, at each of a series of heights: only
 * those within 512 units. */
static void rail_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    const struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    int32_t dy = b->y - sp->pl_obj->b.y;
    if (dy > -(512 << 16) && dy < 512 << 16)
        prop_contact(sp, obj, (uint32_t)w0_s32(obj, 8), UNIT_SCALE, b->rot_y, b->rot_z, 1);
}

static void prop_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    struct live_prop p = live_prop_for(sp->gs.stage, obj->handler_id);
    w0_set32(obj, 8, (int32_t)(PRG_OVERLAY_BASE + p.shape));
    b->work16 = (int16_t)(p.model >> 16);
    b->color = (uint16_t)p.model;
    if (p.flags & PROP_FLOATING) {
        b->frame = (int16_t)((uint16_t)w0_s16(obj, 2) >> 1);
        w0_set16(obj, 2, 0x200);
        w0_set32(obj, 4, b->y);
        w0_set16(obj, 0, 0);
        obj->handler = floating_prop_handler;
        obj->handler_id = 0x060443B8u;
    } else if (p.flags & PROP_SCALED) {
        obj->handler = scaled_prop_handler;
        obj->handler_id = 0x06043E0Cu;
    } else {
        obj->handler = prop_handler;
        obj->handler_id = 0x06043CDEu;
    }
    /* A few overlays put a step of their own before those. */
    if (sp->gs.stage == 4 && (p.init == 0xD7E8 || p.init == 0xD81C))
        obj->handler_id = 0x060BD7D6u;
    if (sp->gs.stage == 4 && p.init == 0xD924)
        obj->handler_id = 0x060BD954u;
    if (sp->gs.stage == 6 && p.init == 0xD8F0)
        obj->handler_id = 0x060BD910u;
    if (sp->gs.stage == 4 && p.init == 0xD75E) {
        b->course = (int8_t)((sp->mare == 1 ? 7 : 12) + (b->rot_z ? 2 : 0));
        b->rot_z = 0;
    }
}

/* ---- Boxes that aren't drawn (0x060444B0, 0x060445A0) ----
 * The placement's angles give the size: units of 4. The game writes it into one shape
 * they all share. */

#define BOX_STOPS_NIGHTS 2
#define BOX_HIGH    6       /* negative: up */
#define BOX_BOUND   8

static int16_t box_side(int16_t angle)
{
    return (int16_t)((uint16_t)angle >> 8 << 2);
}

/* 0x060444EC, a post; 0x060445E4, a box */
static void box_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    const struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    int post = obj->handler_id == 0x060444ECu;
    uint32_t shapes = post ? POST_SHAPES_ADDR : BOX_SHAPES_ADDR;
    const uint8_t *from = sp->nights + (shapes - 0x06004000u);
    uint8_t *box = sp->box_shapes;
    int16_t x = w0_s16(obj, 4), z = w0_s16(obj, 12);
    memcpy(box, from, sizeof sp->box_shapes);
    store_be32(box, (uint32_t)w0_s32(obj, BOX_BOUND));
    store_be16(box + 14, (uint16_t)w0_s16(obj, BOX_HIGH));
    if (post) {
        store_be16(box + 22, (uint16_t)x);
    } else {
        store_be16(box + 18, (uint16_t)-x);
        store_be16(box + 20, (uint16_t)-z);
        store_be16(box + 22, (uint16_t)x);
        store_be16(box + 24, (uint16_t)z);
    }
    prop_contact(sp, obj, shapes, UNIT_SCALE, post ? 0 : b->rot_y, 0, w0_s16(obj, BOX_STOPS_NIGHTS) != 0);
}

/* 0x060444B0 */
static void post_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    struct obj_body *b = &obj->b;
    int16_t high = box_side(b->rot_x), radius = box_side(b->rot_z);
    w0_set16(obj, BOX_HIGH, (int16_t)-high);
    w0_set16(obj, 4, radius);
    w0_set32(obj, BOX_BOUND, high + 2 * radius);
    b->rot_y = b->rot_z = 0;
    obj->handler = box_handler;
    obj->handler_id = 0x060444ECu;
}

/* 0x060445A0 */
static void box_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    struct obj_body *b = &obj->b;
    uint16_t high = (uint16_t)w0_s16(obj, 4);
    int16_t x = box_side(b->rot_x), z = box_side(b->rot_z);
    w0_set16(obj, BOX_HIGH, (int16_t)-high);
    w0_set16(obj, 4, x);
    w0_set16(obj, 12, z);
    w0_set32(obj, BOX_BOUND, high + x + z);
    b->rot_z = 0;
    obj->handler = box_handler;
    obj->handler_id = 0x060445E4u;
}

int solid_bind(struct stage_play *sp, struct obj_node *obj)
{
    switch (obj->handler_id) {
    case 0x0603CF3Cu:
    case 0x0603CF50u:
    case 0x0603D000u: obj->handler = placed_init_handler; return 1;
    case 0x06041A3Cu: obj->handler = humming_solid_handler; return 1;
    case 0x060444B0u: obj->handler = post_init_handler; return 1;
    case 0x060445A0u: obj->handler = box_init_handler; return 1;
    }
    if (obj->handler_id < PRG_OVERLAY_BASE)
        return 0;
    struct live_prop p = live_prop_for(sp->gs.stage, obj->handler_id);
    if (!p.shape)
        return 0;
    if (!(p.flags & PROP_RAIL)) {
        obj->handler = prop_init_handler;
        return 1;
    }
    struct obj_body *b = &obj->b;
    if (p.init < 0xB504) {
        b->rot_y = (int16_t)((p.init - 0xB4BE) / 8 * 0x5555);
        b->y = (int32_t)((((uint32_t)b->y - 0x17A00000u) & 0xFF000000u) + 0x17A00000u);
    } else {
        b->rot_y = (int16_t)(p.init == 0xB504 ? 0x9555 : p.init == 0xB50C ? 0xEAAA : 0x4000);
        b->y = (int32_t)((((uint32_t)b->y - 0x17A00000u) & 0xFF800000u) + 0x17A80000u);
    }
    w0_set32(obj, 8, (int32_t)(PRG_OVERLAY_BASE + p.shape));
    b->vx = sp->pl_obj->b.course_pos;
    b->vy = sp->pl_obj->b.y;
    obj->handler = rail_handler;
    return 1;
}
