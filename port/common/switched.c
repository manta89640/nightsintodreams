/* What the switches work: Splash Garden's flowers and Mystic Forest's hanging lids. The switches
 * themselves are in objects.c. */
#include "stage_internal.h"

#include "be.h"
#include "sfx.h"

#define UNIT 0x10000

/* The states of both, as the game keeps them: offsets into a table of handlers. */
#define FIRST   0
#define SECOND  4
#define THIRD   8
#define FOURTH  12

static int32_t body_w16(const struct obj_body *b)
{
    return (int32_t)((uint32_t)(uint16_t)b->work16 << 16 | b->color);
}

static void body_set_w16(struct obj_body *b, int32_t v)
{
    b->work16 = (int16_t)((uint32_t)v >> 16);
    b->color = (uint16_t)v;
}

/* ---- Splash Garden's flower (PRG4P 0x060BD574) ----
 * It breathes until its switch is turned; then it stands still, opens and bursts. work0+0: which
 * switch; +4 ticks left; +6 where in its breath it is; +8 its turn a tick; gfx how open it is,
 * 16.16; vx and vy how wide and high; work16 and color its state. */

#define FLOWER_LEFT     4
#define FLOWER_PHASE    6
#define FLOWER_STEP     8
#define FLOWER_MODEL    0x0609C9E0u
#define FLOWER_POSES    0x060BD84Cu     /* 3, then (points, how fast to the next) pairs */
#define FLOWER_POINTS   98

static void flower_open(struct stage_play *sp, struct obj_body *b)
{
    const uint8_t *pose = stage_mem(sp, FLOWER_POSES + 4 + 8 * (b->gfx >> 16), 8);
    int32_t at = (int32_t)b->gfx + (pose ? (int32_t)be32(pose + 4) : 0);
    b->gfx = (uint32_t)(at >= 2 * UNIT ? 2 * UNIT : at);
}

/* 0x060BD744: gives chips the first time, then stars, fewer each time. */
static void flower_burst(struct stage_play *sp, struct obj_node *obj)
{
    static const uint8_t gives[4] = { 6, 5, 4, 1 };
    sfx_play(3, 3, 8);          /* 0x060BD754 */
    uint8_t before = sp->flower_bursts[obj->b.work0[0] & 7u]++;
    unsigned n = gives[before < 3 ? before : 3];
    struct obj_body *pl = &sp->pl_obj->b;
    uint8_t was = pl->work0[6];
    pl->work0[6] = 1;           /* so that they fly as they do to the child */
    while (n--)
        item_throw(sp, &obj->b, before != 0);
    pl->work0[6] = was;
    body_set_w16(&obj->b, FOURTH);
}

static void flower_step(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    int phase = (uint16_t)w0_s16(obj, FLOWER_PHASE), left;
    switch (body_w16(b)) {
    case FIRST:
        if (!sp->switches[b->work0[0] & 7u]) {
            w0_set16(obj, FLOWER_PHASE, (int16_t)(phase + 0x400));
            return;
        }
        w0_set16(obj, FLOWER_STEP, phase - 0x4000 > 0x8000 ? 0xCCC : -0xCCC);
        w0_set16(obj, FLOWER_LEFT, 5);
        body_set_w16(b, SECOND);
        return;
    case SECOND: {
        int next = phase + w0_s16(obj, FLOWER_STEP);
        w0_set16(obj, FLOWER_PHASE, (int16_t)next);
        if (phase <= 0x4000 || next == 0x4000) {
            w0_set16(obj, FLOWER_PHASE, 0x4000);
            w0_set16(obj, FLOWER_STEP, 0);
        }
        left = w0_s16(obj, FLOWER_LEFT) - 1;
        w0_set16(obj, FLOWER_LEFT, (int16_t)left);
        if (left == 0) {
            w0_set16(obj, FLOWER_LEFT, 5);
            body_set_w16(b, THIRD);
        }
        return;
    }
    case THIRD:
        if (sp->gs.draw_pass) {
            left = w0_s16(obj, FLOWER_LEFT) - 1;
            w0_set16(obj, FLOWER_LEFT, (int16_t)left);
            if (left == 0)
                flower_burst(sp, obj);
            return;
        }
        flower_open(sp, b);
        w0_set16(obj, FLOWER_PHASE, (int16_t)(phase + 0x1000));
        break;
    default:
        if (sp->gs.draw_pass)
            return;
        w0_set16(obj, FLOWER_PHASE, (int16_t)(phase + 0xA00));
        flower_open(sp, b);
        if (b->gfx == 2 * UNIT) {
            body_set_w16(b, FIRST);
            b->gfx = 0;
        }
        break;
    }
    sp->flower_pose = (int32_t)b->gfx;
}

/* 0x060BD5AC */
static void flower_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    flower_step(sp, obj);
    if (!sp->gs.draw_pass) {
        int32_t s, c;
        math_sincos(w0_s16(obj, FLOWER_PHASE), &s, &c);
        int32_t swell = math_fxmul(2 * s, 0x18000);
        b->vx = 3 * UNIT + swell;
        b->vy = 3 * UNIT + math_fxmul(-2 * s, 0x18000);
        return;
    }
    if (!stage_drawing(sp))
        return;
    uint8_t buf[FLOWER_POINTS * 12];
    const uint8_t *header = gmem_at(&sp->mem, FLOWER_MODEL, 20);
    unsigned count = header ? be32(header + 4) + 1 : 0;
    /* They share their points: all are as open as the one that last moved. */
    const uint8_t *points = count && count <= FLOWER_POINTS
        ? stage_morph_points(sp, FLOWER_POSES, sp->flower_pose, 0, count, buf) : NULL;
    if (!points)
        return;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_rot_y(&sp->ms, b->rot_y);
    mtx_rot_z(&sp->ms, b->rot_z);
    mtx_scale(&sp->ms, b->vx, b->vy, b->vx);
    stage_draw_model_posed(sp, FLOWER_MODEL, 256, b->gouraud, points);
    mtx_pop(&sp->ms);
}

static void flower_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct obj_body *b = &obj->b;
    b->work0[0] = (uint8_t)(w0_s16(obj, 2) >> 5);
    body_set_w16(b, FIRST);
    w0_set16(obj, FLOWER_PHASE, (int16_t)stage_random(user));
    b->gfx = 0;
    obj->handler = flower_handler;
    obj->handler_id = 0x060BD5ACu;
}

/* ---- Mystic Forest's lid (PRG3P 0x060BDAAC) ----
 * It hangs from a frame, and goes up, spinning, while the dream's first switch is on. work0+0
 * counts to the next glow; +4 and +6 its tilts; +8 its spin; +10 its glow; +11, vx and vy where
 * NiGHTS last was clear of it; +12 and +14 where it is in its sway; work16 and color how high it
 * is; frame and rot_x its shapes; vz its speed; course_pos its state. */

#define LID_COUNT   0
#define LID_TILT_X  4
#define LID_TILT_Z  6
#define LID_SPIN    8
#define LID_GLOW    10
#define LID_COURSE  11
#define LID_SWAY    12
#define LID_FRAME   0x060A1F38u
#define LID_MODEL   0x060A1A68u
#define LID_UP      ((int32_t)0xFEE80000)
#define LID_DOWN    ((int32_t)0xFFC40000)
#define SHAPES_UP   0x060BDDBCu
#define SHAPES_DOWN 0x060BDE0Cu

static void lid_set_shapes(struct obj_body *b, uint32_t shapes)
{
    b->frame = (int16_t)(shapes >> 16);
    b->rot_x = (int16_t)shapes;
}

static void lid_moves(struct obj_node *obj, int up)
{
    int spin = w0_s16(obj, LID_SPIN);
    w0_set16(obj, LID_SPIN, (int16_t)(up ? spin + 0x401 : spin & ~1));
    obj->b.vz = 0;
    lid_set_shapes(&obj->b, up ? SHAPES_UP : SHAPES_DOWN);
    obj->b.course_pos = up ? SECOND : FOURTH;
}

/* func_06017A98's answer: NiGHTS goes back to where it was clear, turned round. */
static void lid_touch(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    uint32_t shapes = (uint32_t)(uint16_t)b->frame << 16 | (uint16_t)b->rot_x;
    int hit = 0, r = solid_collide(sp, obj, shapes, UNIT, b->x, b->y, b->z, 4, b->rot_y, 0, &hit);
    if (pl->work0[6])
        return;
    if (r < 0) {
        b->vx = pl->course_pos;
        b->vy = pl->y;
        b->work0[LID_COURSE] = (uint8_t)pl->course;
        return;
    }
    int16_t angle = (int16_t)((hit & 6 ? 0x8000 : 0) - w0_s16(sp->pl_obj, 4));
    w0_set16(sp->pl_obj, 4, angle);
    pl->rot_z = angle;
    sp->pl.inertia_ang = angle;
    sp->pl.pitch_ang = angle;
    pl->course = (int8_t)b->work0[LID_COURSE];
    pl->y = b->vy;
    pl->course_pos = b->vx;
}

static void lid_step(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    int on = sp->switches[0], up = b->course_pos == SECOND || b->course_pos == THIRD;
    if (up ? on == 0 : on == SWITCH_ON) {
        lid_moves(obj, !up);
        return;
    }
    if (b->course_pos == SECOND) {
        b->vz -= 0x8000;
        body_set_w16(b, body_w16(b) + b->vz);
        if (body_w16(b) <= LID_UP) {
            w0_set16(obj, LID_SPIN, (int16_t)(w0_s16(obj, LID_SPIN) & ~1));
            w0_set32(obj, LID_COUNT, 0);
            w0_set16(obj, LID_SWAY, 0);
            b->anim_index = b->anim_timer = 0;
            b->course_pos = THIRD;
        }
    } else if (b->course_pos == THIRD) {
        int32_t s, c;
        w0_set16(obj, LID_SWAY, (int16_t)(w0_s16(obj, LID_SWAY) + 0x100));
        uint16_t sway = (uint16_t)((b->anim_index << 8 | b->anim_timer) + 0x600);
        b->anim_index = (uint8_t)(sway >> 8);
        b->anim_timer = (uint8_t)sway;
        math_sincos((int16_t)sway, &s, &c);
        w0_set16(obj, LID_TILT_X, (int16_t)((0xF00 * s) >> 16));
        w0_set16(obj, LID_TILT_Z, (int16_t)((0xF00 * c) >> 16));
    } else if (b->course_pos == FOURTH) {
        b->vz += 0x8000;
        body_set_w16(b, body_w16(b) + b->vz);
        if (body_w16(b) >= LID_DOWN) {
            w0_set32(obj, LID_TILT_X, 0);
            b->course_pos = FIRST;
        }
    }
}

/* 0x060BDB00 */
static void lid_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    lid_touch(sp, obj);
    if (sp->gs.draw_pass) {
        if (!stage_drawing(sp))
            return;
        mtx_push(&sp->ms);
        mtx_translate(&sp->ms, b->x, b->y, b->z);
        mtx_rot_y(&sp->ms, b->rot_y);
        stage_draw_model(sp, LID_FRAME, 256, b->gouraud);
        mtx_translate(&sp->ms, 0, body_w16(b), 0);
        mtx_rot_x(&sp->ms, w0_s16(obj, LID_TILT_X));
        mtx_rot_y(&sp->ms, w0_s16(obj, LID_SPIN));
        mtx_rot_z(&sp->ms, w0_s16(obj, LID_TILT_Z));
        stage_draw_model_points(sp, LID_MODEL, b->gouraud, NULL);
        mtx_pop(&sp->ms);
        return;
    }
    lid_step(sp, obj);
    uint16_t spin = (uint16_t)w0_s16(obj, LID_SPIN);
    if (spin != 0 && spin != 0x8000)
        w0_set16(obj, LID_SPIN, (int16_t)(spin + 0x400));
    int count = w0_s16(obj, LID_COUNT) + 1;
    w0_set16(obj, LID_COUNT, (int16_t)(count == 4 ? 0 : count));
    if (count != 4)
        return;
    int glow = b->work0[LID_GLOW] + 2 == 16 ? 0 : b->work0[LID_GLOW] + 2;
    b->work0[LID_GLOW] = (uint8_t)glow;
    stage_blend_shading(sp, b->gouraud, 0x060A1F6Cu, 0x060A20FCu, 200, (unsigned)(glow > 8 ? 16 - glow : glow));
}

static void lid_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    int up = sp->switches[0] != 0;
    for (int i = 0; i < 12; i += 4)
        w0_set32(obj, i, 0);
    w0_set16(obj, LID_SWAY, 0);
    b->anim_index = b->anim_timer = 0;
    body_set_w16(b, up ? LID_UP : LID_DOWN);
    lid_set_shapes(b, up ? SHAPES_UP : SHAPES_DOWN);
    b->course_pos = up ? THIRD : FIRST;
    obj->handler = lid_handler;
    obj->handler_id = 0x060BDB00u;
}

int switched_bind(const struct stage_play *sp, struct obj_node *obj)
{
    if (sp->gs.stage == 6 && obj->handler_id == 0x060BD574u)
        obj->handler = flower_init_handler;
    else if (sp->gs.stage == 4 && obj->handler_id == 0x060BDAACu)
        obj->handler = lid_init_handler;
    else
        return 0;
    return 1;
}
