/* What the wind moves: flurries, wind currents and their leaves, wind lifts and
 * pinwheels (0NIGHTS 0x0603EDA0, 0x06040DE0..0x06041280, 0x060417E6..0x06041A1E). */
#include "stage_internal.h"

#include "be.h"

#define UNIT 0x10000

/* Something the wind carries: work0+4 its size or how far apart its two leaves are,
 * 16.16; +8 its time left, which the game also turns it by, so that most of its time
 * goes on turning; +10 its roll. */
#define BLOWN_SIZE  4
#define BLOWN_TIME  8
#define BLOWN_ROLL  10

/* Places something at random on the 255-unit square across the wind, which blows the way
 * from turns, at speed and a little more. */
static void blow(struct stage_play *sp, const struct obj_body *from, int32_t speed,
                 obj_handler_fn handler, uint32_t handler_id)
{
    struct obj_node *n = stage_spawn(sp, OBJ_LIST_EFFECT, handler, handler_id);
    if (!n)
        return;
    int32_t x = ((int32_t)(stage_math_rand(sp) & 0xFFu) - 127) * UNIT;
    int32_t z = ((int32_t)(stage_math_rand(sp) & 0xFFu) - 127) * UNIT;
    int32_t s, c;
    math_sincos_fx(from->rot_z, &s, &c);
    int32_t y = -math_fxmul(x, s);
    x = math_fxmul(x, c);
    math_sincos_fx(from->rot_y, &s, &c);
    n->b.x = from->x + math_fxmul(x, c) - math_fxmul(z, s);
    n->b.y = from->y + y;
    n->b.z = from->z + math_fxmul(z, c) + math_fxmul(x, s);
    n->b.vx = speed + (int32_t)(stage_math_rand(sp) & 0x7FFFu);
    n->b.rot_y = from->rot_y;
    n->b.rot_z = from->rot_z;
}

/* ---- Flurries (0x06040E74): a slope that sheds flakes ---- */

#define FLAKE_MODEL     0x060A2558u

/* 0x06040F70 */
static void flake_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    int time = w0_s16(obj, BLOWN_TIME) - 1;
    if (time < 0) {
        obj_free(sys, obj);
        return;
    }
    b->vx -= 0x1000;
    b->vy += 0x2000;
    b->y += b->vy + b->vx;
    int32_t size = w0_s32(obj, BLOWN_SIZE) + 0xC000;
    w0_set32(obj, BLOWN_SIZE, size);
    w0_set16(obj, BLOWN_TIME, (int16_t)(time + 0x200));
    w0_set16(obj, BLOWN_ROLL, (int16_t)(w0_s16(obj, BLOWN_ROLL) - 0x400));
    if (!stage_drawing(sp))
        return;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_rot_y(&sp->ms, w0_s16(obj, BLOWN_TIME));
    mtx_rot_z(&sp->ms, (int16_t)(w0_s16(obj, BLOWN_ROLL) + 0x4000));
    mtx_scale(&sp->ms, size, size, size);
    stage_draw_model(sp, FLAKE_MODEL, 256, b->gouraud);
    mtx_pop(&sp->ms);
}

/* 0x06040F48 */
static void flake_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    obj->b.gfx = 0x060BBD58u;
    w0_set16(obj, BLOWN_TIME, 120);
    w0_set32(obj, BLOWN_SIZE, 8 * UNIT);
    obj->b.work16 = 0x80;
    obj->handler = flake_handler;
    obj->handler_id = 0x06040F70u;
}

/* 0x06040E84: a flake every 8 ticks. */
static void flurry_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj) || (sp->gs.tick_count & 7u))
        return;
    blow(sp, &obj->b, 0x20000, flake_init_handler, 0x06040F48u);
}

/* 0x06040E74 */
static void flurry_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    obj->b.gfx = 0x06040E74u;
    obj->handler = flurry_handler;
    obj->handler_id = 0x06040E84u;
}

/* ---- Leaves, in pairs that spread as they turn about each other ---- */

#define LEAF_FRAMES 0x060B84BCu     /* Spring Valley's */
#define LEAF_SCRIPT 0x060B87BCu

static void leaves_init(struct obj_node *obj, obj_handler_fn handler, uint32_t handler_id)
{
    obj->b.gfx = LEAF_FRAMES;
    w0_set16(obj, BLOWN_TIME, 90);
    w0_set32(obj, BLOWN_SIZE, 8 * UNIT);
    obj->handler = handler;
    obj->handler_id = handler_id;
}

static void leaves_draw(struct stage_play *sp, struct obj_node *obj, int16_t yaw, int16_t roll)
{
    struct obj_body *b = &obj->b;
    if (!stage_drawing(sp))
        return;
    int32_t apart = w0_s32(obj, BLOWN_SIZE);
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_rot_y(&sp->ms, yaw);
    mtx_rot_z(&sp->ms, (int16_t)(roll + 0x4000));
    for (int side = 1; side >= -1; side -= 2) {
        mtx_push(&sp->ms);
        mtx_translate(&sp->ms, side * apart, 0, 0);
        stage_draw_billboard_unscaled(sp, b);
        mtx_pop(&sp->ms);
    }
    mtx_pop(&sp->ms);
}

/* 0x0604191C: a wind current's. */
static void current_leaves_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    int time = w0_s16(obj, BLOWN_TIME) - 1;
    if (time < 0) {
        obj_free(sys, obj);
        return;
    }
    b->vx -= 0x1000;
    int32_t s, c;
    math_sincos_fx(b->rot_z, &s, &c);
    int32_t along = math_fxmul(b->vx, s), down = math_fxmul(b->vx, c);
    math_sincos_fx(b->rot_y, &s, &c);
    b->x -= math_fxmul(along, c);
    b->y += down;
    b->z += math_fxmul(along, s);
    w0_set32(obj, BLOWN_SIZE, w0_s32(obj, BLOWN_SIZE) + 0xC000);
    w0_set16(obj, BLOWN_TIME, (int16_t)(time + 0x200));
    w0_set16(obj, BLOWN_ROLL, (int16_t)(w0_s16(obj, BLOWN_ROLL) - 0x400));
    spr_anim_step(sp, obj, LEAF_SCRIPT);
    leaves_draw(sp, obj, w0_s16(obj, BLOWN_TIME), w0_s16(obj, BLOWN_ROLL));
}

/* 0x060418F8 */
static void current_leaves_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    leaves_init(obj, current_leaves_handler, 0x0604191Cu);
}

/* 0x06041808: a lift's, that fall. */
static void lift_leaves_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    int time = w0_s16(obj, BLOWN_TIME) - 1;
    if (time < 0) {
        obj_free(sys, obj);
        return;
    }
    w0_set16(obj, BLOWN_TIME, (int16_t)time);
    b->vy += 0x1000;
    b->y += b->vy;
    w0_set32(obj, BLOWN_SIZE, w0_s32(obj, BLOWN_SIZE) + 0xC000);
    b->rot_y = (int16_t)(b->rot_y + 0x200);
    b->rot_z = (int16_t)(b->rot_z - 0x400);
    spr_anim_step(sp, obj, LEAF_SCRIPT);
    /* The game looks up the roll's sine, but turns them by its place in the table. */
    int entry = (uint16_t)(b->rot_z + 8) >> 4;
    leaves_draw(sp, obj, b->rot_y, (int16_t)(entry * 2));
}

/* 0x060417E6 */
static void lift_leaves_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    leaves_init(obj, lift_leaves_handler, 0x06041808u);
}

/* ---- Wind currents (0x0603EDA0): they push NiGHTS along their roll ----
 * work0 is how hard, 16.16. */

static void current_sound(struct stage_play *sp, const struct obj_body *b)
{
    static const struct near_sound valley = { .range = 0x100, .ticks = 120, .loudest = 127, .voice = 2,
                                              .ctl = 6, .bank = 3, .song = 11 };
    static const struct near_sound others = { .range = 0x100, .ticks = 120, .loudest = 127, .voice = 4,
                                              .ctl = 6, .bank = 3, .song = 13 };
    if (sp->gs.stage == 0)
        sfx_near(sp, b, &valley);
    else if (sp->gs.stage == 12 || sp->gs.stage == 14)
        sfx_near(sp, b, &others);
}

/* 0x0603EDB4 */
static void current_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    const struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    current_sound(sp, b);
    const struct obj_body *pl = &sp->pl_obj->b;
    if (pl->work0[6])       /* the child */
        return;
    unsigned stage = sp->gs.stage;
    if (stage != 6 && stage != 12 && stage != 14 && !(sp->gs.tick_count & 3u))
        blow(sp, b, 0x80000, current_leaves_init_handler, 0x060418F8u);
    if (sp->gs.freeze)
        return;
    const uint8_t *shape = stage_mem(sp, 0x0603D9AAu, 14);
    int32_t push = w0_s32(obj, 0);
    if (shape && !shape_contains_point(shape, UNIT, b->x, b->y, b->z, b->rot_y, b->rot_z, pl->x, pl->y, pl->z)) {
        push += 0x8000;
        if (push > 0x60000) push = 0x60000;
    } else {
        push -= 0x2000;
        if (push < 0) push = 0;
    }
    w0_set32(obj, 0, push);
    int32_t s, c;
    math_sincos_fx(b->rot_z, &s, &c);
    sp->push_vx -= math_fxmul(s, push);
    sp->push_vy += math_fxmul(c, push);
}

/* 0x0603EDA0 */
static void current_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    w0_set32(obj, 0, 0);
    obj->handler = current_handler;
    obj->handler_id = 0x0603EDB4u;
}

/* ---- Trees and bushes that shed leaves when the child walks into them ----
 * work0+0: 1, two chips are hidden in it; +1: ticks until it sheds again. */

#define TREE        0x0604104Cu     /* the child can't walk through it */
#define BUSH        0x06041194u
#define TREE_SHAPES 0x06041034u
#define TREE_LEAVES 0x060412BCu     /* eight pairs: x and z from the child, and a word */

static void tree_touch(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    if (obj->handler_id == TREE)
        solid_collide(sp, obj, TREE_SHAPES, UNIT, b->x, b->y, b->z, 4, 0, 0, NULL);
    if (stage_obj_near_player(sp, b->x, b->y - 60 * UNIT, b->z, 70 * UNIT) < 0)
        return;
    if (b->work0[0] == 1) {
        b->work0[0] = 0;
        item_spill(sp, b);
        item_spill(sp, b);
        return;
    }
    const uint8_t *leaves = gmem_at(&sp->mem, TREE_LEAVES, 8 * 12);
    if (!(sp->pl.held & 15u) || (int8_t)b->work0[1] > 0 || !leaves)
        return;
    b->work0[1] = 30;
    for (int i = 0; i < 8; i++, leaves += 12) {
        struct obj_node *n = stage_spawn(sp, OBJ_LIST_EFFECT, lift_leaves_init_handler, 0x060417E6u);
        if (n) {
            n->b.x = pl->x + (int32_t)be32(leaves);
            n->b.y = pl->y - 16 * UNIT;
            n->b.z = pl->z + (int32_t)be32(leaves + 4);
        }
        b->vy = (int32_t)be32(leaves + 8);  /* meant for the leaves, surely */
    }
}

/* 0x0604104C and 0x06041194 */
static void tree_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    int wait = (int8_t)b->work0[1] - 1;
    if (wait >= 0)
        b->work0[1] = (uint8_t)wait;
    if (!sp->gs.freeze && sp->pl_obj->b.work0[6])
        tree_touch(sp, obj);
    if (!stage_drawing(sp))
        return;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_rot_y(&sp->ms, sp->cam.gbr_yaw);
    stage_draw_model(sp, obj->handler_id == TREE ? 0x0609B9E8u : 0x0609BAC8u, 256, b->gouraud);
    mtx_pop(&sp->ms);
}

/* ---- Pinwheels (0x06040DE0) ----
 * work0+2: how fast it turns; +4 its scale, 8.8. */

static void pinwheel_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    b->work16 = w0_s16(obj, 4);
    b->gfx = 0x060B883Eu;
    b->frame = 0;
    b->rot_z = (int16_t)(b->rot_z + w0_s16(obj, 2));
    if (!stage_drawing(sp))
        return;
    int32_t scale = b->work16 * 256;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_scale(&sp->ms, scale, scale, scale);
    stage_draw_billboard_unscaled(sp, b);
    mtx_rot_y(&sp->ms, sp->cam.gbr_yaw);
    mtx_rot_z(&sp->ms, b->rot_z);
    stage_draw_model_points(sp, 0x0609BB24u, b->gouraud, NULL);
    mtx_pop(&sp->ms);
}

int wind_bind(struct obj_node *obj)
{
    switch (obj->handler_id) {
    case 0x06040E74u: obj->handler = flurry_init_handler; return 1;
    case 0x0603EDA0u: obj->handler = current_init_handler; return 1;
    case TREE:
    case BUSH: obj->handler = tree_handler; return 1;
    case 0x06040DE0u: obj->handler = pinwheel_handler; return 1;
    default: return 0;
    }
}
