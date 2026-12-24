/* Soft Museum (stage 8), where everything gives: its floor, springs, walls, platforms,
 * capsules, squeeze gates and cannons, and the points for tricks between two bounces
 * (PRG5P 0x060BD1E4..0x060BF5DC). */
#include <string.h>

#include "stage_internal.h"

#include "be.h"
#include "sfx.h"

#define UNIT 0x10000

static uint32_t body_model(const struct obj_body *b)
{
    return (uint32_t)(uint16_t)b->work16 << 16 | b->color;
}

static void set_model(struct obj_body *b, uint32_t model)
{
    b->work16 = (int16_t)(model >> 16);
    b->color = (uint16_t)model;
}

/* The word at +12, half of it past work0. */
static uint32_t body_word12(const struct obj_body *b)
{
    return (uint32_t)b->work0[12] << 24 | (uint32_t)b->work0[13] << 16 | (uint32_t)b->anim_index << 8 | b->anim_timer;
}

static void set_word12(struct obj_body *b, uint32_t v)
{
    b->work0[12] = (uint8_t)(v >> 24);
    b->work0[13] = (uint8_t)(v >> 16);
    b->anim_index = (uint8_t)(v >> 8);
    b->anim_timer = (uint8_t)v;
}

/* ---- Models that bend ----
 * A row of poses (stage_morph_points) moves a model of its own, which stands in for the
 * object's usual one; gfx is the place in the row. */

static uint32_t row_poses(const struct stage_play *sp, uint32_t row)
{
    const uint8_t *n = stage_mem(sp, row, 4);
    return n ? be32(n) : 1;
}

/* The next place in the row; 1 at its end. */
static int row_step(const struct stage_play *sp, struct obj_body *b, uint32_t row)
{
    const uint8_t *step = stage_mem(sp, row + 8 + 8 * (b->gfx >> 16), 4);
    if (step)
        b->gfx += be32(step);
    return !step || b->gfx >= (row_poses(sp, row) - 1) << 16;
}

/* The game bends one thing at a time into its buffers, so the wobbling props miss a turn
 * whenever something else has bent. */
static void bend_start(struct stage_play *sp, struct obj_body *b)
{
    b->gfx = 0;
    sp->wobble.busy = 1;
}

static int bend_step(struct stage_play *sp, struct obj_body *b, uint32_t row)
{
    if (row_step(sp, b, row))
        return 1;
    sp->wobble.busy = 1;
    return 0;
}

enum bent_draw { BENT_PLAIN, BENT_MIRRORED, BENT_NO_RADIUS };

/* The model in the pose at a place in row; part, which of the row's models it is. */
static void draw_bent(struct stage_play *sp, const struct obj_node *obj, uint32_t model, uint32_t row,
                      uint32_t at, unsigned part, enum bent_draw how)
{
    uint8_t buf[160 * 12];
    const uint8_t *header = gmem_at(&sp->mem, model, 8);
    uint32_t last = (row_poses(sp, row) - 1) << 16;
    unsigned count = header ? be32(header + 4) + (how != BENT_NO_RADIUS) : 0;
    if (!count || count > sizeof buf / 12)
        return;
    const uint8_t *points = stage_morph_points(sp, row, (int32_t)(at < last ? at : last), part, count, buf);
    if (how == BENT_NO_RADIUS)
        stage_draw_model_points(sp, model, obj->b.gouraud, points);
    else if (how == BENT_MIRRORED)
        stage_draw_model_mirrored(sp, model, w0_s16(obj, 4), obj->b.gouraud, points);
    else
        stage_draw_model_posed(sp, model, w0_s16(obj, 4), obj->b.gouraud, points);
}

/* An object of two halves, the second the first one's mirror image along x or z. */
static void draw_halves(struct stage_play *sp, const struct obj_node *obj, uint32_t row, int bent, int along_z)
{
    uint32_t model = body_model(&obj->b);
    for (int half = 0; half < 2; half++) {
        if (half)
            mtx_scale(&sp->ms, along_z ? UNIT : -UNIT, UNIT, along_z ? -UNIT : UNIT);
        if (bent)
            draw_bent(sp, obj, model, row, obj->b.gfx, 0, half ? BENT_MIRRORED : BENT_PLAIN);
        else if (half)
            stage_draw_model_mirrored(sp, model, w0_s16(obj, 4), obj->b.gouraud, NULL);
        else
            stage_draw_model(sp, model, w0_s16(obj, 4), obj->b.gouraud);
    }
}

static void place(struct stage_play *sp, const struct obj_body *b)
{
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
}

/* ---- The player ---- */

static int is_child(const struct stage_play *sp)
{
    return sp->pl_obj->b.work0[6] != 0;
}

/* func_060260C0, with the overlay's part of it: NiGHTS bounces up, or down. */
static void bounce_nights(struct stage_play *sp, int down)
{
    int trick = player_bounce(&sp->pl, sp->pl_obj, &sp->pw, down);
    if (trick) {
        sp->rubber.trick = (uint8_t)trick;
        sp->rubber.state = FLOOR_STRUCK;
    }
}

/* The child is thrown into the air. */
static void throw_child(struct stage_play *sp, int32_t vy, int32_t speed)
{
    struct obj_body *pl = &sp->pl_obj->b;
    sp->pl.action = -127;
    pl->draw_flags &= (uint8_t)~8u;
    pl->vy = vy;
    sp->pl.thrust = speed;
    sp->pl.anim.motion_req = 0x81;
    sp->pl.dash = 0;
    sp->pl.jump_kind = 4;
}

/* ---- The floor (0x060BF230) ----
 * It gives under the child, and bulges towards NiGHTS; terrain_rubber_step bends the
 * land by what this works out. work0+0: ticks to wait; +4: how far the child has it bent;
 * vx: how far it can bend here. */

#define FLOOR_WAIT 0
#define FLOOR_BENT 4
#define FULL_BEND  0x100
#define FLAT_AREAS 0x060BF5DCu      /* x and z from, x and z to, whole areas; then -1 */
#define MAX_RIPPLES 2

/* 0x060BF584: a ripple dies out. work0: its height, phase, the phase's step and what the
 * height loses a tick. */
static void ripple_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    int32_t s, c;
    w0_set16(obj, 2, (int16_t)(w0_s16(obj, 2) + w0_s16(obj, 4)));
    math_sincos((uint16_t)w0_s16(obj, 2), &s, &c);
    int16_t height = (int16_t)(w0_s16(obj, 0) + w0_s16(obj, 6));
    if (height <= 0) {
        sp->rubber.ripples--;
        obj_free(sys, obj);
        return;
    }
    w0_set16(obj, 0, height);
    sp->rubber.amp = (int16_t)(sp->rubber.amp + math_mul_hi((int32_t)height << 16, s << 2));
}

static void spawn_ripple(struct stage_play *sp, uint16_t phase, int height, int loss)
{
    struct obj_node *n = stage_spawn(sp, OBJ_LIST_EFFECT, ripple_handler, 0x060BF584u);
    sp->rubber.ripples++;
    if (!n)
        return;
    w0_set16(n, 0, (int16_t)height);
    w0_set16(n, 2, (int16_t)phase);
    w0_set16(n, 4, 0x400);
    w0_set16(n, 6, (int16_t)-loss);
}

/* How far the floor can bend at (x, z): not in the flat areas, less close to them. */
static int32_t floor_give(const struct stage_play *sp, int32_t x, int32_t z)
{
    const int32_t edge = 128 << 16;
    const uint8_t *area;
    for (uint32_t at = FLAT_AREAS; (area = stage_mem(sp, at, 16)) && be32(area) != ~0u; at += 16) {
        int32_t x0 = (int32_t)be32(area), z0 = (int32_t)be32(area + 4);
        int32_t x1 = (int32_t)be32(area + 8), z1 = (int32_t)be32(area + 12);
        if (x <= x0 || x >= x1 || z <= z0 || z >= z1)
            continue;
        if (x > x0 + edge && x < x1 - edge && z > z0 + edge && z < z1 - edge)
            return 0;
        int32_t in = x1 - x;
        if (z1 - z < in) in = z1 - z;
        if (x - x0 < in) in = x - x0;
        if (z - z0 < in) in = z - z0;
        return FULL_BEND - (int32_t)((uint32_t)in >> 16) * 2;
    }
    return FULL_BEND;
}

/* 0x060BF37C: the floor or the ceiling, whichever is nearer, bulges towards NiGHTS. */
static int32_t floor_towards_nights(struct stage_play *sp, int32_t give)
{
    const struct obj_body *pl = &sp->pl_obj->b;
    int32_t ceiling, floor;
    ground_height(&sp->ground, pl->x, pl->z, pl->y, &ceiling, &floor);
    int32_t above = pl->y - ceiling, below = floor - pl->y;
    int up = below > above;
    sp->rubber.grid = up;
    int32_t bend = 0x180 - (int32_t)((uint32_t)(up ? above : below) >> 16) * 2;
    if (bend <= 0)
        return 0;
    if (!up)
        return bend;
    return bend > give ? -give : -bend;
}

/* How far the floor is bent this tick, before the ripples. */
static int32_t floor_bend(struct stage_play *sp, struct obj_node *obj, int32_t give)
{
    int child = is_child(sp), standing = sp->pl.action == 0;
    int32_t bent = w0_s32(obj, FLOOR_BENT);
    uint8_t *state = &sp->rubber.state;

    if (*state == FLOOR_STRUCK) {           /* 0x060BF524: NiGHTS bounced off something */
        if (!sp->rubber.ripples)
            spawn_ripple(sp, sp->rubber.grid ? 0 : 0x8000, 0x200, 6);
        *state = FLOOR_STILL;
    }
    switch (*state) {
    case FLOOR_STILL:                       /* 0x060BF348 */
        if (!child)
            return floor_towards_nights(sp, give);
        if (!standing) {
            w0_set16(obj, FLOOR_WAIT, 15);
            w0_set32(obj, FLOOR_BENT, give);
            *state = FLOOR_LEFT;
        }
        return give;
    case FLOOR_LEFT:                        /* 0x060BF424 */
        if (w0_s16(obj, FLOOR_WAIT) == 1) {
            *state = FLOOR_RISING;
            if (sp->rubber.ripples < MAX_RIPPLES)
                spawn_ripple(sp, 0x8000, bent, 3);
            return bent;
        }
        w0_set16(obj, FLOOR_WAIT, (int16_t)(w0_s16(obj, FLOOR_WAIT) - 1));
        /* fall through */
    case FLOOR_RISING:                      /* 0x060BF446 */
        if (!child)
            break;
        if (standing) {
            *state = FLOOR_SINKING;
            return bent;
        }
        if ((bent -= 8) <= 0) {
            *state = FLOOR_FLAT;
            bent = 0;
        }
        w0_set32(obj, FLOOR_BENT, bent);
        return bent;
    case FLOOR_FLAT:                        /* 0x060BF4A4 */
        if (!child)
            break;
        if (standing) {
            *state = FLOOR_SINKING;
            if (sp->rubber.ripples < MAX_RIPPLES)
                spawn_ripple(sp, 0, give, 3);
        }
        return 0;
    case FLOOR_SINKING:                     /* 0x060BF4D8 */
        if (!child)
            break;
        if (!standing) {
            *state = FLOOR_LEFT;
            return bent;
        }
        if ((bent += 8) >= FULL_BEND) {
            *state = FLOOR_STILL;
            bent = FULL_BEND;
        }
        w0_set32(obj, FLOOR_BENT, bent);
        return bent;
    }
    *state = FLOOR_STILL;                   /* the child has become NiGHTS */
    return give;
}

/* 0x060BF244 */
static void floor_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    const struct obj_body *pl = &sp->pl_obj->b;
    int32_t give = floor_give(sp, pl->x, pl->z);
    obj->b.vx = give;
    int32_t bend = floor_bend(sp, obj, give);
    sp->rubber.amp = (int16_t)(bend > give ? give : bend);
    if (is_child(sp))
        sp->rubber.grid = 0;
    sp->rubber.x = (int16_t)(pl->x >> 16);
    sp->rubber.z = (int16_t)(pl->z >> 16);
}

/* ---- The spring cushion (0x060BD1E4) ----
 * work0+0: ticks the player is held on it; +2: a turn for the bend from below, which leans
 * the way the player came from; +12: the row it bends along; rot_z: where it sends NiGHTS. */

#define SPRING_MODEL    0x060A07F4u
#define SPRING_BENT     0x060A0808u
#define SPRING_SHAPES   0x060BD5A8u
#define BEND_FROM_TOP   0x060BD57Cu
#define BEND_FROM_SIDE  0x060BD550u

enum { SPRING_STILL = 0x060BD200, SPRING_HOLDS = 0x060BD428, SPRING_SWINGS = 0x060BD498 };

static int spring_contact(struct stage_play *sp, struct obj_node *obj, int *hit)
{
    const struct obj_body *b = &obj->b;
    return solid_collide(sp, obj, SPRING_SHAPES, UNIT, b->x, b->y, b->z, 4, 0, 0, hit);
}

static void spring_draw(struct stage_play *sp, const struct obj_node *obj)
{
    const struct obj_body *b = &obj->b;
    if (!stage_drawing(sp))
        return;
    place(sp, b);
    mtx_rot_y(&sp->ms, b->rot_y + w0_s16(obj, 2));
    draw_halves(sp, obj, body_word12(b), body_model(b) == SPRING_BENT, 1);
    mtx_pop(&sp->ms);
}

static void spring_bend(struct stage_play *sp, struct obj_node *obj, uint32_t row, uint32_t state)
{
    set_model(&obj->b, SPRING_BENT);
    set_word12(&obj->b, row);
    bend_start(sp, &obj->b);
    obj->handler_id = state;
    sfx_play(3, 3, 8);          /* 0x060BD35A */
}

/* The end of the hold (0x060BD428). */
static void spring_launch(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *pl = &sp->pl_obj->b;
    sp->pl.flags &= (uint8_t)~PLAYER_MOVE_LOCK;
    if (is_child(sp)) {
        throw_child(sp, -7 * UNIT, sp->pl.thrust + 3 * UNIT);
        return;
    }
    int16_t dir = obj->b.rot_z;
    pl->rot_z = dir;
    w0_set16(sp->pl_obj, 4, dir);
    sp->pl.inertia_ang = dir;
    sp->pl.pitch_ang = dir;
    pl->vx = pl->vy = 0;
    sp->pl.inertia += 9 * UNIT;
    obj->handler_id = SPRING_SWINGS;
}

static void spring_still(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    int hit = 0, r = spring_contact(sp, obj, &hit);
    if (r < 0) {
        b->vx = pl->course_pos;
        b->vy = pl->y;
    } else if (hit & 4) {                   /* on top */
        sp->pl.flags |= PLAYER_MOVE_LOCK;
        w0_set16(obj, 0, 10);
        spring_bend(sp, obj, BEND_FROM_TOP, SPRING_HOLDS);
    } else if (is_child(sp)) {
        return;
    } else if (hit == 1) {                  /* against its side */
        sp->pl.inertia_ang = (int16_t)(sp->pl.inertia_ang + 0x8000);
        sp->pl.inertia = 8 * UNIT;
        int32_t ahead = path_dist(&sp->path, b->course, b->course_pos, pl->course, pl->course_pos);
        w0_set16(obj, 2, ahead > 0 ? 0 : (int16_t)0x8000);
        spring_bend(sp, obj, BEND_FROM_SIDE, SPRING_SWINGS);
    } else {                                /* from below */
        w0_set16(sp->pl_obj, 4, (int16_t)(0x8000 - w0_s16(sp->pl_obj, 4)));
        pl->rot_z = (int16_t)(0x8000 - pl->rot_z);
        sp->pl.inertia_ang = (int16_t)(0x8000 - sp->pl.inertia_ang);
        sp->pl.pitch_ang = (int16_t)(0x8000 - sp->pl.pitch_ang);
        pl->y = b->vy;
        pl->course_pos = b->vx;
        spring_bend(sp, obj, BEND_FROM_TOP, SPRING_SWINGS);
    }
}

static void spring_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (obj->handler_id == SPRING_STILL) {
        if (spawn_check_despawn(&sp->spawn, sys, obj))
            return;
        spring_still(sp, obj);
        spring_draw(sp, obj);
        return;
    }
    if (obj->handler_id == SPRING_HOLDS) {
        w0_set16(obj, 0, (int16_t)(w0_s16(obj, 0) - 1));
        if (!w0_s16(obj, 0))
            spring_launch(sp, obj);
    }
    int hit = 0, r = spring_contact(sp, obj, &hit);
    if (!is_child(sp))
        nights_solid_bounce(sp, obj, r, hit);
    spring_draw(sp, obj);
    if (!sp->gs.draw_pass && bend_step(sp, &obj->b, body_word12(&obj->b))) {
        set_model(&obj->b, SPRING_MODEL);
        obj->handler_id = SPRING_STILL;
    }
}

/* ---- The wall that stretches (0x060BD618) ----
 * NiGHTS pushes it out until it snaps; for the child it slides aside. work0+0: its state;
 * +1: the side NiGHTS came from; +4: how far it has slid; +8: where NiGHTS touched it. */

#define WALL_MODEL  0x0609F04Cu
#define WALL_BENT   0x0609F060u
#define WALL_POSES  0x060BD8D0u
#define WALL_SHAPES 0x060BD904u
#define WALL_SIDE   1
#define WALL_SLIDE  4
#define WALL_TOUCH  8

enum { WALL_STILL = 0, WALL_PUSHED = 4, WALL_SNAPS = 8 };

static void wall_draw(struct stage_play *sp, const struct obj_node *obj)
{
    const struct obj_body *b = &obj->b;
    uint32_t model = body_model(b);
    if (!stage_drawing(sp))
        return;
    place(sp, b);
    mtx_rot_y(&sp->ms, b->rot_y);
    if (is_child(sp))
        mtx_translate(&sp->ms, w0_s32(obj, WALL_SLIDE), 0, 0);
    int mirrored = b->work0[WALL_SIDE] != 1;
    if (mirrored)
        mtx_scale(&sp->ms, UNIT, UNIT, -UNIT);
    if (model == WALL_BENT)
        draw_bent(sp, obj, model, WALL_POSES, b->gfx, 0, mirrored ? BENT_MIRRORED : BENT_PLAIN);
    else if (mirrored)
        stage_draw_model_mirrored(sp, model, w0_s16(obj, 4), b->gouraud, NULL);
    else
        stage_draw_model(sp, model, w0_s16(obj, 4), b->gouraud);
    mtx_pop(&sp->ms);
}

static void wall_child(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    const int32_t open = 176 * UNIT, step = 8 * UNIT;
    int near = stage_obj_near_player(sp, b->x, b->y, b->z, 240 * UNIT) >= 0;
    set_model(b, WALL_MODEL);
    int32_t slide = w0_s32(obj, WALL_SLIDE) + (near ? step : -step);
    w0_set32(obj, WALL_SLIDE, slide > open ? open : slide < 0 ? 0 : slide);
    solid_collide(sp, obj, WALL_SHAPES, UNIT, b->x, b->y, b->z, 4, b->rot_y, 0, NULL);
}

/* 0x060BD75A, 0x060BD7C8 and 0x060BD880 */
static void wall_nights(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    if (b->work0[0] == WALL_SNAPS) {
        if (sp->gs.draw_pass)
            return;
        b->gfx -= b->gfx >> 3;
        if (b->gfx < 0x4000) {
            set_model(b, WALL_MODEL);
            b->gfx = 0;
            b->work0[0] = WALL_STILL;
        }
        sp->wobble.busy = 1;
        return;
    }
    if (b->work0[0] == WALL_PUSHED && sp->gs.draw_pass)
        return;
    int32_t from = path_dist(&sp->path, b->course, b->course_pos, pl->course, pl->course_pos);
    if (b->work0[0] == WALL_STILL) {
        if (from <= 40 * UNIT && from > -40 * UNIT) {
            set_model(b, WALL_BENT);
            w0_set32(obj, WALL_TOUCH, from);
            b->work0[WALL_SIDE] = from <= 0;
            b->work0[0] = WALL_PUSHED;
            bend_start(sp, b);
        }
        return;
    }
    int32_t push = from - w0_s32(obj, WALL_TOUCH);
    int through = b->work0[WALL_SIDE] == 1 ? push >= 0 && push <= 240 * UNIT : push < 0 && push > -240 * UNIT;
    if (!through) {
        b->work0[0] = WALL_SNAPS;
        return;
    }
    sp->push_vx = -push >> 5;
    b->work0[WALL_SIDE] = push > 0;
    int32_t s, c;
    math_sincos((uint32_t)math_fxmul(push > 0 ? push : -push, 29), &s, &c);
    b->gfx = (uint32_t)math_fxmul(20 * UNIT, s);
    sp->wobble.busy = 1;
}

/* 0x060BD63C */
static void wall_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    if (is_child(sp))
        wall_child(sp, obj);
    else
        wall_nights(sp, obj);
    wall_draw(sp, obj);
}

/* ---- The capsule (0x060BD91E) ----
 * A step on it or a touch breaks it, and it gives up two chips. vx: it hangs from the
 * ceiling; its colour and the word before: how high it is; work0+2: ticks until it breaks;
 * +12: its chips' turn. */

#define CAPSULE_SHAPES  0x060BDCB4u
#define CAPSULE_PLACES  0x060AEEF8u     /* of its parts */
#define CAPSULE_PARTS   0x060AEF58u
#define CAPSULE_N_PARTS 8
#define CHIP_SCRIPT     0x06014076u

enum { CAPSULE_WHOLE = 0x060BD960, CAPSULE_STRUCK = 0x060BDB5C, CAPSULE_BROKEN = 0x060BDBE4 };

static int capsule_part(struct stage_play *sp, unsigned i, struct vec3 *at, uint32_t *model)
{
    const uint8_t *p = gmem_at(&sp->mem, CAPSULE_PLACES + 12 * i, 12);
    const uint8_t *m = gmem_at(&sp->mem, CAPSULE_PARTS + 4 * i, 4);
    if (!p || !m)
        return 0;
    *at = (struct vec3){ (int32_t)be32(p), (int32_t)be32(p + 4), (int32_t)be32(p + 8) };
    *model = be32(m);
    return 1;
}

static void capsule_draw(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    if (!stage_drawing(sp))
        return;
    place(sp, b);
    if (obj->handler_id != CAPSULE_BROKEN) {
        mtx_rot_y(&sp->ms, b->rot_y);
        for (unsigned i = 0; i < CAPSULE_N_PARTS; i++) {
            struct vec3 at;
            uint32_t model;
            if (!capsule_part(sp, i, &at, &model))
                break;
            mtx_push(&sp->ms);
            mtx_translate(&sp->ms, at.x, at.y, at.z);
            if (i == 0)     /* its radius is scaled by half of a pointer */
                stage_draw_model(sp, model, (int)((CAPSULE_PLACES + 12) >> 16), b->gouraud);
            else
                stage_draw_model_points(sp, model, b->gouraud, NULL);
            mtx_pop(&sp->ms);
        }
    }
    mtx_rot_y(&sp->ms, w0_s16(obj, 12));
    mtx_translate(&sp->ms, 8 * UNIT, 0, 0);
    stage_draw_billboard_unscaled(sp, b);
    mtx_translate(&sp->ms, -16 * UNIT, 0, 0);
    stage_draw_billboard_unscaled(sp, b);
    mtx_pop(&sp->ms);
}

/* It keeps to the floor or ceiling, which moves. */
static void capsule_settle(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    int32_t ceiling, floor;
    ground_height(&sp->ground, b->x, b->z, b->y, &ceiling, &floor);
    b->y = (b->vx ? ceiling : floor) + (int32_t)body_model(b);
}

static void capsule_burst(struct stage_play *sp, const struct obj_body *b)
{
    int32_t first_y = 0;
    for (unsigned i = 0; i < CAPSULE_N_PARTS; i++) {
        struct vec3 at;
        uint32_t model;
        if (!capsule_part(sp, i, &at, &model))
            return;
        if (i)
            at.y += first_y;
        else
            first_y = at.y;
        spawn_fragment(sp, b, &at, model, (int32_t)(stage_random(sp) & (i ? 0x1FFFu : 0x7FFFu)), i == 0);
    }
}

static int capsule_touched(struct stage_play *sp, struct obj_node *obj)
{
    const struct obj_body *b = &obj->b;
    if (!is_child(sp))
        return stage_obj_near_player(sp, b->x, b->y, b->z, 56 * UNIT) >= 0;
    int hit = 0;
    return solid_collide(sp, obj, CAPSULE_SHAPES, UNIT, b->x, b->y, b->z, 4, 0, 0, &hit) >= 0 && (hit & 4);
}

static void capsule_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (obj->handler_id == CAPSULE_WHOLE) {
        if (spawn_check_despawn(&sp->spawn, sys, obj))
            return;
        if (capsule_touched(sp, obj)) {
            sfx_play(2, 3, 10);     /* 0x060BD9B2, 0x060BDA38 */
            b->work0[2] = 24;
            obj->handler_id = CAPSULE_STRUCK;
            if (is_child(sp))
                throw_child(sp, -5 * UNIT, 2 * UNIT);
            else
                bounce_nights(sp, b->vx != 0);
        }
    } else if (b->work0[2] > 1) {
        b->work0[2]--;
    } else if (obj->handler_id == CAPSULE_STRUCK) {
        capsule_burst(sp, b);
        obj->handler_id = CAPSULE_BROKEN;
    } else {
        struct obj_body chip = *b;
        chip.frame = 0;
        chip.anim_index = chip.anim_timer = 0;
        item_spawn_fly(sp, sys, &chip);
        item_spawn_fly(sp, sys, &chip);
        stage_mark_collected(sp, obj);
        obj_free(sys, obj);
        return;
    }
    if (sp->gs.draw_pass) {
        capsule_draw(sp, obj);
        return;
    }
    if (obj->handler_id != CAPSULE_BROKEN)
        w0_set16(obj, 12, (int16_t)(w0_s16(obj, 12) + 0x800));
    capsule_settle(sp, obj);
    spr_anim_step(sp, obj, CHIP_SCRIPT);
}

/* ---- The squeeze gate (0x060BDCCC) ----
 * It holds the player for 12 ticks, then pushes them on. work0+0: the ticks left. */

#define GATE_MODEL  0x060AE9D8u
#define GATE_BENT   0x060AE9ECu
#define GATE_SHAPES 0x060BDF84u

/* 0x060BDF04, 0x060BDF0E: a push along the course, a little less each tick. */
static void gate_push_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (!(sp->pl.flags & PLAYER_MOVE_LOCK))
        sp->pl_obj->b.course_pos += obj->b.vx;
    obj->handler_id = 0x060BDF0Eu;
    if (obj->b.vx <= 2 * UNIT)
        obj_free(sys, obj);
    else
        obj->b.vx -= 2 * UNIT;
}

static void gate_draw(struct stage_play *sp, const struct obj_node *obj)
{
    if (!stage_drawing(sp))
        return;
    place(sp, &obj->b);
    mtx_rot_y(&sp->ms, obj->b.rot_y);
    draw_halves(sp, obj, GATE_TRACK, body_model(&obj->b) == GATE_BENT, 0);
    mtx_pop(&sp->ms);
}

static void gate_still(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    int32_t left = b->course_pos - sp->pl_obj->b.course_pos;
    int entered = !is_child(sp) && left > 0 && left <= 8 * UNIT;
    if (!entered)
        entered = solid_collide(sp, obj, GATE_SHAPES, UNIT, b->x, b->y, b->z, 4, b->rot_y, 0, NULL) >= 0 &&
                  !is_child(sp);
    if (!entered)
        return;
    sp->pl.flags |= PLAYER_MOVE_LOCK;
    w0_set16(obj, 0, 12);
    set_model(b, GATE_BENT);
    bend_start(sp, b);
    obj->handler_id = GATE_HOLD;
    sfx_play(2, 3, 17);         /* 0x060BDDA6 */
}

static void gate_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (obj->handler_id == GATE_IDLE) {
        if (spawn_check_despawn(&sp->spawn, sys, obj))
            return;
        gate_still(sp, obj);
        gate_draw(sp, obj);
        return;
    }
    if (obj->handler_id == GATE_HOLD) {
        w0_set16(obj, 0, (int16_t)(w0_s16(obj, 0) - 1));
        if (!w0_s16(obj, 0)) {
            sp->pl.flags &= (uint8_t)~PLAYER_MOVE_LOCK;
            if (!sp->pl.dash)
                sp->pl.anim.motion_req = 55;
            struct obj_node *push = stage_spawn(sp, OBJ_LIST_EFFECT, gate_push_handler, 0x060BDF04u);
            if (push)
                push->b.vx = 32 * UNIT;
            obj->handler_id = GATE_RELEASE;
        }
    }
    gate_draw(sp, obj);
    if (!sp->gs.draw_pass && bend_step(sp, &obj->b, GATE_TRACK)) {
        set_model(&obj->b, GATE_MODEL);
        obj->handler_id = GATE_IDLE;
    }
}

/* ---- The cannon (0x060BDFA0) ----
 * It swallows NiGHTS, swings round and fires; for the child it is something to stand on.
 * work0+0: ticks until it fires; +2: how far it is turned aside; +8: the height of its mouth;
 * vz and work0+4: how fast it draws NiGHTS in, along the course and down; frame: how far its
 * jaw is open. Its jaw's model is at +12. */

#define CANNON_MODEL  0x06098854u
#define CANNON_JAW    0x0609896Cu
#define CANNON_BENT   0x06098868u
#define CANNON_BENT_JAW 0x06098980u
#define CANNON_SHAPES 0x060BE384u
#define CANNON_SCALE  0x1A000
#define CANNON_DROP   4
#define CANNON_MOUTH  8

static void cannon_models(struct obj_body *b, int bent)
{
    set_model(b, bent ? CANNON_BENT : CANNON_MODEL);
    set_word12(b, bent ? CANNON_BENT_JAW : CANNON_JAW);
}

static void cannon_draw(struct stage_play *sp, const struct obj_node *obj)
{
    const struct obj_body *b = &obj->b;
    int bent = body_model(b) == CANNON_BENT;
    if (!stage_drawing(sp))
        return;
    place(sp, b);
    mtx_rot_y(&sp->ms, b->rot_y + w0_s16(obj, 2));
    mtx_rot_x(&sp->ms, b->rot_x);
    mtx_scale(&sp->ms, CANNON_SCALE, CANNON_SCALE, CANNON_SCALE);
    if (bent)
        draw_bent(sp, obj, CANNON_BENT, CANNON_TRACK, b->gfx, 0, BENT_PLAIN);
    else
        stage_draw_model(sp, CANNON_MODEL, w0_s16(obj, 4), b->gouraud);
    mtx_translate(&sp->ms, 0, -62 * UNIT, 32 * UNIT);
    mtx_rot_x(&sp->ms, b->frame);
    if (bent)
        draw_bent(sp, obj, CANNON_BENT_JAW, CANNON_TRACK, b->gfx, 1, BENT_NO_RADIUS);
    else
        stage_draw_model_points(sp, CANNON_JAW, b->gouraud, NULL);
    mtx_pop(&sp->ms);
}

/* 0x060BDFE8 */
static void cannon_waits(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    if (is_child(sp)) {
        if (b->frame)
            b->frame = (int16_t)(b->frame + 0x800 < 0 ? b->frame + 0x800 : 0);
    } else {
        int32_t d = path_dist(&sp->path, b->course, b->course_pos, pl->course, pl->course_pos);
        int16_t angle = math_atan2(w0_s32(obj, CANNON_MOUTH) - pl->y, d);
        if (angle <= 0 && angle > -0x2000) {
            sp->pl.flags |= PLAYER_MOVE_LOCK;
            w0_set16(obj, 0, 20);
            b->vz = pl->vx;
            w0_set32(obj, CANNON_DROP, pl->vy);
            w0_set32(obj, CANNON_MOUTH, w0_s32(obj, CANNON_MOUTH) + 40 * UNIT);
            cannon_models(b, 1);
            bend_start(sp, b);
            obj->handler_id = CANNON_PULL;
        }
    }
    int hit = 0;
    int r = solid_collide(sp, obj, CANNON_SHAPES, CANNON_SCALE, b->x, b->y, b->z, 4,
                          (int16_t)(b->rot_y + w0_s16(obj, 2)), 0, &hit);
    if (!is_child(sp))
        nights_solid_bounce(sp, obj, r, hit);
}

/* 0x060BE1E8 */
static void cannon_pulls(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    b->vz += 0x8000;
    w0_set32(obj, CANNON_DROP, w0_s32(obj, CANNON_DROP) + UNIT);
    pl->course_pos += b->vz;
    pl->y += w0_s32(obj, CANNON_DROP);
    int over = pl->course_pos > b->course_pos, in = pl->y > w0_s32(obj, CANNON_MOUTH);
    if (over)
        pl->course_pos = b->course_pos;
    if (in)
        pl->y = w0_s32(obj, CANNON_MOUTH);
    if (over && in)
        obj->handler_id = CANNON_TURN;
}

/* 0x060BE240 */
static void cannon_turns(struct obj_node *obj)
{
    if (obj->b.frame)
        obj->b.frame += 0x400;
    w0_set16(obj, 2, (int16_t)(w0_s16(obj, 2) - 0x400));
    if (!w0_s16(obj, 2))
        obj->handler_id = CANNON_WAIT;
}

static void cannon_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    if (obj->handler_id == CANNON_IDLE) {
        if (spawn_check_despawn(&sp->spawn, sys, obj))
            return;
        cannon_waits(sp, obj);
        cannon_draw(sp, obj);
        return;
    }
    if (obj->handler_id == CANNON_WAIT) {
        w0_set16(obj, 0, (int16_t)(w0_s16(obj, 0) - 1));
        if (!w0_s16(obj, 0)) {
            sfx_play(2, 3, 16);     /* 0x060BE292 */
            player_dash_launch(&sp->pl, sp->pl_obj, obj, 32 * UNIT);
            sp->pl.flags &= (uint8_t)~PLAYER_MOVE_LOCK;
            obj->handler_id = CANNON_FIRE;
        }
    }
    if (is_child(sp)) {             /* 0x060BE19A: the time ran out inside */
        pl->y = b->y - 180 * UNIT;
        b->frame = -0x3000;
        cannon_models(b, 0);
        obj->handler_id = CANNON_IDLE;
        return;
    }
    pl->vx = 0;
    pl->vy = -10 * UNIT;
    if (sp->gs.draw_pass) {
        cannon_draw(sp, obj);
    } else if (obj->handler_id == CANNON_PULL) {
        cannon_pulls(sp, obj);
    } else if (obj->handler_id == CANNON_TURN) {
        cannon_turns(obj);
    } else if (bend_step(sp, b, CANNON_TRACK)) {
        cannon_models(b, 0);
        obj->handler_id = CANNON_IDLE;
    }
}

/* ---- Things that stand on the floor and move with it ---- */

/* The heights of the ceiling and the floor there; those far away keep theirs. */
static void follow_floor(struct stage_play *sp, struct obj_body *b, int32_t above)
{
    int32_t ceiling, floor;
    ground_height(&sp->ground, b->x, b->z, b->y, &ceiling, &floor);
    b->y = b->rot_x ? ceiling - above : floor + above;
}

/* 0x060BE3D0: a picture of a flower */
static void flower_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    if (!sp->gs.draw_pass) {
        if (stage_obj_near_player(sp, b->x, b->y, b->z, 256 * UNIT) >= 0)
            follow_floor(sp, b, 0);
    } else if (stage_drawing(sp)) {
        place(sp, b);
        stage_draw_billboard_unscaled(sp, b);
        mtx_pop(&sp->ms);
    }
}

/* ---- Props that wobble (0x060BE7C8..0x060BE838) ----
 * One object moves their models: every 30 ticks a sort that is about has its turn, and all
 * of that sort wobble together. work0+0: twenty times the sort, as the game has it; +2 set:
 * it never does. */

static const struct wobbler {
    uint32_t init, model, bent, row;
} wobblers[WOBBLERS] = {
    { 0x060BE7C8, 0x0609BF08, 0x0609BF30, 0x060BE5A8 },
    { 0x060BE7E4, 0x0609BEF4, 0x0609BF44, 0x060BE5CC },
    { 0x060BE800, 0x0609BF1C, 0x0609BF58, 0x060BE600 },
    { 0x060BE81C, 0x060AC394, 0x060AC3A8, 0x060BE648 },
    { 0x060BE838, 0x060ACE18, 0x060ACE2C, 0x060BE624 },
};
#define WOBBLER_SHAPES 0x060BE854u

/* 0x060BE4D8, 0x060BE538 */
static void wobble_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (sp->gs.draw_pass)
        return;
    if (obj->handler_id == 0x060BE4D8u) {
        unsigned i;
        for (i = 0; i < WOBBLERS; i++) {
            uint8_t about = sp->wobble.about[i];
            sp->wobble.about[i] = 0;
            if (about && sp->wobble.wait[i] == 1)
                break;
            if (about)
                sp->wobble.wait[i]--;
        }
        if (i == WOBBLERS)
            return;
        sp->wobble.sort = (uint8_t)i;
        b->gfx = 0;
        obj->handler_id = 0x060BE538u;
    }
    int skip = sp->wobble.busy;     /* something else has bent this tick */
    sp->wobble.busy = 0;
    if (skip)
        return;
    if (row_step(sp, b, wobblers[sp->wobble.sort].row)) {
        sp->wobble.wait[sp->wobble.sort] = 30;
        sp->wobble.about[0] = sp->wobble.about[1] = sp->wobble.about[2] = 0;
        obj->handler_id = 0x060BE4D8u;
    }
    const struct wobbler *w = &wobblers[sp->wobble.sort];
    const uint8_t *header = gmem_at(&sp->mem, w->bent, 8);
    unsigned count = header ? be32(header + 4) + 1 : 0;     /* and the radius */
    uint32_t last = (row_poses(sp, w->row) - 1) << 16;
    if (count > WOBBLER_POINTS)
        return;
    const uint8_t *points = stage_morph_points(sp, w->row, (int32_t)(b->gfx < last ? b->gfx : last), 0, count,
                                               sp->wobble.points);
    if (points && points != sp->wobble.points)
        memcpy(sp->wobble.points, points, count * 12);
}

/* 0x060BE6A2 */
static void wobbler_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    unsigned sort = (unsigned)w0_s16(obj, 0) / 20u;
    int scale = w0_s16(obj, 4);
    if (spawn_check_despawn(&sp->spawn, sys, obj) || sort >= WOBBLERS)
        return;
    if (!sp->gs.freeze) {
        sp->wobble.about[sort] = 1;
        prop_contact(sp, obj, WOBBLER_SHAPES, scale * 256, b->rot_y, b->rot_z, 0);
    }
    if (!sp->gs.draw_pass) {
        if (stage_obj_near_player(sp, b->x, b->y, b->z, 256 * UNIT) >= 0)
            follow_floor(sp, b, 16 * UNIT);
        return;
    }
    if (!stage_drawing(sp))
        return;
    place(sp, b);
    mtx_scale(&sp->ms, scale * 256, scale * 256, scale * 256);
    mtx_rot_y(&sp->ms, b->rot_y);
    if (b->rot_z)
        mtx_rot_z(&sp->ms, b->rot_z);
    if (w0_s16(obj, 2) && sort == sp->wobble.sort)
        stage_draw_model_posed(sp, wobblers[sort].bent, scale, b->gouraud, sp->wobble.points);
    else
        stage_draw_model(sp, wobblers[sort].model, scale, b->gouraud);
    mtx_pop(&sp->ms);
}

/* ---- The platforms that take a few hits (0x060BE974) ----
 * rot_x: twelve times the hits left; work0+4: the scale, 8.8; +6: ticks; +7: still touched;
 * +8: the model it goes back to; +12: hit from below. */

#define PLATFORM_LOOKS  0x060BE92Cu     /* by hits left: a model, the same bent, its points */
#define PLATFORM_POSES  0x060BED1Cu
#define PLATFORM_SHAPES 0x060BED00u
#define PLATFORM_TICKS  6
#define PLATFORM_HELD   7
#define PLATFORM_NEXT   8

enum {
    PLATFORM_STILL = 0x060BE9A0, PLATFORM_FALLS = 0x060BEB72,
    PLATFORM_HIT = 0x060BEBD4, PLATFORM_SWINGS = 0x060BEC74,
};

static void platform_draw(struct stage_play *sp, const struct obj_node *obj)
{
    const struct obj_body *b = &obj->b;
    int32_t scale = w0_s16(obj, 4) * 256;
    if (!stage_drawing(sp))
        return;
    place(sp, b);
    mtx_scale(&sp->ms, scale, scale, scale);
    mtx_rot_y(&sp->ms, b->rot_y);
    if (b->rot_z)
        mtx_rot_z(&sp->ms, b->rot_z);
    if (obj->handler_id == PLATFORM_HIT || obj->handler_id == PLATFORM_SWINGS)
        draw_bent(sp, obj, body_model(b), PLATFORM_POSES, b->gfx, 0, BENT_PLAIN);
    else
        stage_draw_model(sp, body_model(b), w0_s16(obj, 4), b->gouraud);
    mtx_pop(&sp->ms);
}

static void platform_hit(struct stage_play *sp, struct obj_node *obj, int below)
{
    struct obj_body *b = &obj->b;
    b->rot_z = below ? (int16_t)0x8000 : 0;
    b->work0[PLATFORM_HELD] = 1;
    b->rot_x -= 12;
    if (b->rot_x < 0) {                 /* that was the last */
        sfx_play(2, 3, 12);     /* 0x060BEA28 */
        b->rot_x = 0x800;
        b->vy = below ? -8 * UNIT : 0;
        b->work0[PLATFORM_TICKS] = 40;
        sp->pl_obj->b.draw_flags &= (uint8_t)~8u;
        obj->handler_id = PLATFORM_FALLS;
        score_add(sp, 100, 1);
        return;
    }
    const uint8_t *look = stage_mem(sp, PLATFORM_LOOKS + (uint32_t)b->rot_x, 12);
    if (!look)
        return;
    set_word12(b, (uint32_t)below);
    w0_set32(obj, PLATFORM_NEXT, (int32_t)be32(look));
    set_model(b, be32(look + 4));
    w0_set32(obj, 0, (int32_t)be32(look + 8));
    sp->pl.flags |= PLAYER_MOVE_LOCK;
    b->work0[PLATFORM_TICKS] = 3;
    bend_start(sp, b);
    obj->handler_id = PLATFORM_HIT;
}

static int platform_contact(struct stage_play *sp, struct obj_node *obj, int *hit)
{
    const struct obj_body *b = &obj->b;
    return solid_collide(sp, obj, PLATFORM_SHAPES, w0_s16(obj, 4) * 256, b->x, b->y, b->z, 4, b->rot_y, 0, hit);
}

/* 0x060BE9A0 */
static void platform_still(struct stage_play *sp, struct obj_node *obj)
{
    int hit = 0;
    if (platform_contact(sp, obj, &hit) >= 0) {
        if (hit & 6) {
            if (!obj->b.work0[PLATFORM_HELD])
                platform_hit(sp, obj, !(hit & 4));
            return;
        }
        if (!is_child(sp)) {
            int16_t angle = (int16_t)-w0_s16(sp->pl_obj, 4);
            w0_set16(sp->pl_obj, 4, angle);
            sp->pl_obj->b.rot_z = angle;
            sp->pl.inertia_ang = angle;
            sp->pl.pitch_ang = angle;
        }
    }
    obj->b.work0[PLATFORM_HELD] = 0;
}

/* 0x060BEB72: spins faster and faster the other way, blinks and is gone. */
static void platform_falls(struct stage_play *sp, struct obj_sys *sys, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    if (sp->gs.draw_pass) {
        b->rot_x -= 63;
        b->rot_y += b->rot_x;
        b->rot_z += b->rot_x;
        if (b->work0[PLATFORM_TICKS] > 30 || !(b->work0[PLATFORM_TICKS] & 1))
            platform_draw(sp, obj);
        return;
    }
    if (b->work0[PLATFORM_TICKS] == 1) {
        stage_mark_collected(sp, obj);
        obj_free(sys, obj);
        return;
    }
    b->work0[PLATFORM_TICKS]--;
    b->vy += UNIT;
    b->y += b->vy;
}

static void platform_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (obj->handler_id == PLATFORM_STILL) {
        if (spawn_check_despawn(&sp->spawn, sys, obj))
            return;
        if (!sp->gs.freeze)
            platform_still(sp, obj);
        platform_draw(sp, obj);
        return;
    }
    if (obj->handler_id == PLATFORM_FALLS) {
        platform_falls(sp, sys, obj);
        return;
    }
    if (obj->handler_id == PLATFORM_HIT && --b->work0[PLATFORM_TICKS] == 0) {
        int below = body_word12(b) != 0;
        sp->pl.flags &= (uint8_t)~PLAYER_MOVE_LOCK;
        sfx_play(2, 3, 11);     /* 0x060BEBFA */
        obj->handler_id = PLATFORM_SWINGS;
        if (is_child(sp))
            throw_child(sp, below ? 7 * UNIT : -7 * UNIT, sp->pl.thrust + 3 * UNIT);
        else
            bounce_nights(sp, below);
    }
    platform_contact(sp, obj, NULL);
    platform_draw(sp, obj);
    if (!sp->gs.draw_pass && bend_step(sp, b, PLATFORM_POSES)) {
        set_model(b, (uint32_t)w0_s32(obj, PLATFORM_NEXT));
        obj->handler_id = PLATFORM_STILL;
    }
}

/* ---- Tricks between bounces (0x060BED40) ----
 * While NiGHTS bounces, each trick motion not yet seen gives 100 points, and so does each
 * whole turn; a bounce gives 10 more than the one before, and one off a slanted edge
 * starts that count again. work0+2: the motion last seen; +4: the count; +9: which of the five
 * angles a fifth of a turn apart, from +16 on, have been passed, and 0x80 once they are
 * set; +10: NiGHTS' last angle. */

#define TRICK_MOTIONS  0x060BF1A8u      /* the motions, words; then -1 */
#define TRICKS_MAX     30
#define TRICK_MOTION   2
#define TRICK_COUNT    4
#define TRICK_PASSED   9
#define TRICK_ANGLE    10
#define TRICK_TURNED   0x9F
#define TRICK_CHANNEL  6

enum { TRICKS_WAIT = 0x060BED64, TRICKS_SCORE = 0x060BEE3C };

/* 0x060BF176: the bonus time doesn't double these. */
static void trick_bounce_points(struct stage_play *sp, struct obj_node *obj)
{
    uint8_t bonus = sp->score.bonus_time;
    w0_set32(obj, TRICK_COUNT, w0_s32(obj, TRICK_COUNT) + 10);
    sp->score.bonus_time = 0;
    score_add(sp, w0_s32(obj, TRICK_COUNT), 1);
    sp->score.bonus_time = bonus;
    score_link_only(sp);
}

/* 0x060BEEBC: is it a trick, and new? */
static int trick_is_new(struct stage_play *sp, int16_t motion)
{
    const uint8_t *m;
    for (unsigned i = 0; i < TRICKS_MAX && (m = stage_mem(sp, TRICK_MOTIONS + 4 * i, 4)) && be32(m) != ~0u; i++) {
        if ((int32_t)be32(m) == motion && !(sp->rubber.tricks_done >> i & 1)) {
            sp->rubber.tricks_done |= 1u << i;
            return 1;
        }
    }
    return 0;
}

/* 0x060BEF58: did the turn from one angle to another, the short way, pass mark? */
static int turned_past(uint16_t from, uint16_t to, uint16_t mark)
{
    int32_t a = from, b = to, d = b - a;
    if (d < 0x8000 && d >= -0x8000)
        return (mark >= a) != (mark >= b);
    int32_t a_low = d > 0 ? a : a - UNIT, b_low = d > 0 ? b - UNIT : b;
    return (mark >= a_low) != (mark >= b_low) || (mark >= a_low + UNIT) != (mark >= b_low + UNIT);
}

/* A turn is whole when all five angles have been passed; 1 on that tick. */
static int trick_turned(struct obj_node *obj, int16_t angle)
{
    struct obj_body *b = &obj->b;
    int16_t was = w0_s16(obj, TRICK_ANGLE);
    int16_t *marks[5] = { &b->work16, (int16_t *)&b->color, &b->frame, &b->rot_x, &b->rot_y };
    if (!b->work0[TRICK_PASSED]) {
        if (angle == was)
            return 0;
        for (int i = 0; i < 5; i++)
            *marks[i] = (int16_t)(angle + 1 + 0x3333 * i);
        b->work0[TRICK_PASSED] = 0x80;
    } else {
        for (int i = 0; i < 5; i++)
            if (turned_past((uint16_t)was, (uint16_t)angle, (uint16_t)*marks[i]))
                b->work0[TRICK_PASSED] |= (uint8_t)(1 << i);
    }
    w0_set16(obj, TRICK_ANGLE, angle);
    if (b->work0[TRICK_PASSED] != TRICK_TURNED)
        return 0;
    b->work0[TRICK_PASSED] = 0;
    return 1;
}

static void tricks_wait(struct stage_play *sp, struct obj_node *obj)
{
    if (is_child(sp) || sp->mare == 0 || sp->mare == 2 || !sp->rubber.trick)
        return;
    sp->rubber.trick = 0;
    sp->rubber.tricks_done = 0;
    obj->b.work0[TRICK_PASSED] = 0;
    w0_set32(obj, TRICK_COUNT, 0);
    w0_set16(obj, TRICK_MOTION, sp->pl.anim.motion_req);
    w0_set16(obj, TRICK_ANGLE, sp->pl_obj->b.rot_z);
    sfx_play(TRICK_CHANNEL, 3, 13);         /* 0x060BEDEA */
    obj->handler_id = TRICKS_SCORE;
}

static void tricks_score(struct stage_play *sp, struct obj_node *obj)
{
    int16_t motion = sp->pl.anim.motion_req;
    int trick = sp->rubber.trick;
    if (is_child(sp) || sp->pl.mode != PLAYER_MODE_BOUNCE) {
        sfx_stop(TRICK_CHANNEL);            /* 0x060BEE20 */
        obj->handler_id = TRICKS_WAIT;
        return;
    }
    sp->rubber.trick = 0;
    if (trick == 1) {
        sfx_play(3, 3, 14);                 /* 0x060BEE6C */
        trick_bounce_points(sp, obj);
    } else if (trick) {
        sfx_play(3, 3, 11);                 /* 0x060BEE98 */
        sp->score.links = 0;
        w0_set32(obj, TRICK_COUNT, 0);
    } else {
        int changed = motion != w0_s16(obj, TRICK_MOTION);
        w0_set16(obj, TRICK_MOTION, motion);
        if (changed && trick_is_new(sp, motion)) {
            sfx_play(4, 1, 20);             /* 0x060BEEF0 */
            score_add(sp, 100, 1);
            score_link_only(sp);
        } else if (trick_turned(obj, sp->pl_obj->b.rot_z)) {
            sfx_play(4, 1, 20);             /* 0x060BF168 */
            trick_bounce_points(sp, obj);
        }
    }
}

static void tricks_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    if (obj->handler_id == TRICKS_WAIT)
        tricks_wait(user, obj);
    else
        tricks_score(user, obj);
}

/* ---- Placements ---- */

static void museum_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    switch (obj->handler_id) {
    case 0x060BD1E4u:
        w0_set16(obj, 0, 0);
        b->gfx = 0;
        set_model(b, SPRING_MODEL);
        obj->handler = spring_handler;
        obj->handler_id = SPRING_STILL;
        return;
    case 0x060BD618u:
        w0_set32(obj, 0, 0);
        w0_set32(obj, WALL_SLIDE, 0);
        set_model(b, WALL_MODEL);
        set_word12(b, WALL_POSES);
        obj->handler = wall_handler;
        obj->handler_id = 0x060BD63Cu;
        return;
    case 0x060BD91Eu:
        b->gfx = CHIP_FRAMES;
        b->frame = 0;
        b->anim_index = b->anim_timer = 0;
        b->vx = b->rot_x != 0;
        set_model(b, (uint32_t)(b->rot_x ? 16 * UNIT : -16 * UNIT));
        capsule_settle(sp, obj);
        obj->handler = capsule_handler;
        obj->handler_id = CAPSULE_WHOLE;
        return;
    case GATE_INIT:
        w0_set32(obj, 0, 0);
        set_model(b, GATE_MODEL);
        obj->handler = gate_handler;
        obj->handler_id = GATE_IDLE;
        return;
    case 0x060BDFA0u:
        b->rot_x = -0x1000;
        b->rot_z = -0x3000;
        b->frame = -0x3000;
        w0_set16(obj, 0, 0);
        w0_set16(obj, 2, 0x4000);
        w0_set32(obj, CANNON_MOUTH, b->y - 96 * UNIT);
        b->gfx = 0;
        cannon_models(b, 0);
        obj->handler = cannon_handler;
        obj->handler_id = CANNON_IDLE;
        return;
    case 0x060BE39Cu:
        b->gfx = 0x060BB4BCu;
        b->anim_index = b->anim_timer = 0;
        follow_floor(sp, b, 0);
        obj->handler = flower_handler;
        obj->handler_id = 0x060BE3D0u;
        return;
    case 0x060BE974u: {
        w0_set32(obj, 0, 0);
        b->rot_x = (int16_t)(((uint16_t)b->rot_x >> 12) * 12);
        const uint8_t *look = stage_mem(sp, PLATFORM_LOOKS + (uint32_t)b->rot_x, 4);
        set_model(b, look ? be32(look) : 0);
        obj->handler = platform_handler;
        obj->handler_id = PLATFORM_STILL;
        return;
    }
    }
    for (unsigned i = 0; i < WOBBLERS; i++) {
        if (wobblers[i].init != obj->handler_id)
            continue;
        w0_set16(obj, 0, (int16_t)(20 * i));
        w0_set32(obj, 8, (int32_t)WOBBLER_SHAPES);
        set_word12(b, wobblers[i].model);
        set_model(b, wobblers[i].bent);
        follow_floor(sp, b, 16 * UNIT);
        obj->handler = wobbler_handler;
        obj->handler_id = 0x060BE6A2u;
        return;
    }
}

int museum_bind(const struct stage_play *sp, struct obj_node *obj)
{
    static const uint32_t inits[] = {
        0x060BD1E4, 0x060BD618, 0x060BD91E, GATE_INIT, 0x060BDFA0, 0x060BE39C, 0x060BE974,
        0x060BE7C8, 0x060BE7E4, 0x060BE800, 0x060BE81C, 0x060BE838,
    };
    if (sp->gs.stage != 8)
        return 0;
    for (unsigned i = 0; i < sizeof inits / sizeof *inits; i++) {
        if (inits[i] == obj->handler_id) {
            obj->handler = museum_init_handler;
            return 1;
        }
    }
    return 0;
}

void museum_floor_init(struct stage_play *sp)
{
    stage_spawn(sp, OBJ_LIST_STAGE, floor_handler, 0x060BF244u);
}

void museum_init(struct stage_play *sp)
{
    for (unsigned i = 0; i < WOBBLERS; i++)
        sp->wobble.wait[i] = 30;
    stage_spawn(sp, OBJ_LIST_EFFECT, wobble_handler, 0x060BE4D8u);
    stage_spawn(sp, OBJ_LIST_EFFECT, tricks_handler, TRICKS_WAIT);
}
