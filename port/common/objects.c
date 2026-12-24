/* The standard objects the dreams share: 0NIGHTS' handlers that are neither
 * pickups (stage.c), rings (rings.c) nor the Ideya Capture (capture.c). */
#include "stage_internal.h"

#include <string.h>

#include "be.h"
#include "live.h"
#include "sfx.h"

/* ---- Flashes: the whole picture lighter for a moment ---- */

#define FLASH_LEVEL 2
#define FLASH_STEP  4
#define FLASH_TICKS 6

/* 0x06033114 */
static void flash_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    int16_t level = (int16_t)(w0_s16(obj, FLASH_LEVEL) + w0_s16(obj, FLASH_STEP));
    w0_set16(obj, FLASH_LEVEL, level);
    if (sp->gs.draw_pass)
        sp->colour_offset[0] = sp->colour_offset[1] = level;    /* not the blue */
    int16_t left = (int16_t)(w0_s16(obj, FLASH_TICKS) - 1);
    if (left == 0)
        obj_free(sys, obj);
    else
        w0_set16(obj, FLASH_TICKS, left);
}

/* 0x060330F4 */
static void flash_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    w0_set16(obj, FLASH_LEVEL, 0x100);
    w0_set16(obj, FLASH_STEP, -0x20);
    w0_set16(obj, FLASH_TICKS, 8);
    obj->handler = flash_handler;
    obj->handler_id = 0x06033114u;
}

#define SPARK_FRAMES 0x060139CCu

void spawn_flash(struct stage_play *sp)
{
    stage_spawn(sp, OBJ_LIST_EFFECT, flash_init_handler, 0x060330F4u);
}

/* ---- Hidden bonuses (0x06042E48, 0x06042E5C, 0x06042E70) ----
 * Nothing shows until a paraloop goes round the place. The bonus then springs out,
 * bobs and flaps two wings until NiGHTS takes it. */

enum { BIGGER_LOOPS, CHIP_MAGNET, FULL_DASH };

/* Where the game has pointers to the kind's own draw and take functions, work0[0] is the
 * kind here; +8 and +10 are the bob's phase and its step, +12 the height, whole units.
 * The wings' turn is the height's fraction too, so they shake it a little: anim_index
 * and anim_timer in the game's record, work72 here. */
#define BONUS_KIND  0
#define BOB_PHASE   8
#define BOB_STEP    10
#define BONUS_Y     12
#define wing_turn   work72

static void bonus_draw(struct stage_play *sp, const struct obj_node *obj)
{
    static const struct { uint32_t body, more[3]; } models[] = {
        [BIGGER_LOOPS] = { 0x0608D424u, { 0x0608D660u } },
        [CHIP_MAGNET] = { 0x0608DD10u, { 0x0608DDFCu, 0x0608DE88u, 0x0608DF14u } },
        [FULL_DASH] = { 0x0608E534u, { 0x0608E620u } },
    };
    const struct obj_body *b = &obj->b;
    unsigned kind = b->work0[BONUS_KIND];
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_rot_y(&sp->ms, b->rot_y);
    mtx_scale(&sp->ms, b->vx, b->vy, b->vx);
    stage_draw_model(sp, models[kind].body, 256, b->gouraud);
    for (int i = 0; i < 3 && models[kind].more[i]; i++)
        stage_draw_model_points(sp, models[kind].more[i], b->gouraud, NULL);
    mtx_push(&sp->ms);
    mtx_rot_y(&sp->ms, (int16_t)b->wing_turn);
    mtx_translate(&sp->ms, 28 << 16, 0, 0);
    stage_draw_model_points(sp, 0x0608E808u, b->gouraud, NULL);
    mtx_pop(&sp->ms);
    mtx_rot_y(&sp->ms, (int16_t)-b->wing_turn);
    mtx_translate(&sp->ms, -(28 << 16), 0, 0);
    stage_draw_model_points(sp, 0x0608E7ACu, b->gouraud, NULL);
    mtx_pop(&sp->ms);
}

/* 0x06042FF6 */
static void bonus_show(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    if (sp->gs.draw_pass) {
        if (stage_drawing(sp))
            bonus_draw(sp, obj);
        return;
    }
    int32_t s, c;
    int16_t phase = (int16_t)(w0_s16(obj, BOB_PHASE) + w0_s16(obj, BOB_STEP));
    w0_set16(obj, BOB_PHASE, phase);
    math_sincos((uint32_t)phase, &s, &c);
    b->y = (int32_t)((uint32_t)(uint16_t)w0_s16(obj, BONUS_Y) << 16 | (uint16_t)b->wing_turn) +
           math_fxmul(s, 32 << 16);
    math_sincos((uint32_t)phase * 4, &s, &c);
    b->wing_turn = (int16_t)math_fxmul(s, 0x5555);
}

/* 0x060431D8, 0x06043248: chips and stars come to NiGHTS from further off (D_060431D4),
 * for 300 of the ticks that don't draw. (The Nightopian that circles NiGHTS meanwhile
 * isn't drawn.) */
static void magnet_effect_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (!sp->gs.draw_pass && --sp->live.attract_ticks == 0)
        obj_free(sys, obj);
}

static void bonus_take(struct stage_play *sp, unsigned kind)
{
    switch (kind) {
    case BIGGER_LOOPS: sp->paraloop_bigger = 600; break;    /* 0x06043198 */
    case CHIP_MAGNET:                                       /* 0x060431A8 */
        if (!sp->live.attract_ticks)
            stage_spawn(sp, OBJ_LIST_EFFECT, magnet_effect_handler, 0x06043248u);
        sp->live.attract_ticks = 300;
        break;
    case FULL_DASH: sp->dash_stock = 99; break;             /* 0x060431C8 */
    }
}

/* 0x06042FD0 */
static void bonus_out_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    const struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    if (stage_obj_near_player(sp, b->x, b->y, b->z, 32 << 16) < 0) {
        bonus_show(sp, obj);
        return;
    }
    sfx_play(4, 1, 28);     /* 0x060430D8 */
    bonus_take(sp, b->work0[BONUS_KIND]);
    stage_mark_consumed(sp, obj);
    obj_free(sys, obj);
}

/* 0x06042F30, F5C, F80, FA8: it springs out: by how much its width and height grow a
 * tick, until one of them is just so. */
static void bonus_spring_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    static const struct { int32_t wide, high, until; int which; uint32_t next; } springs[] = {
        { 0x2000, 0x2000, 0x8000, 0, 0x06042F5Cu },
        { 0x2000, 0, 0x18000, 0, 0x06042F80u },
        { -0x2000, 0x2000, 0x18000, 1, 0x06042FA8u },
        { 0x2000, -0x2000, 0x10000, 1, 0x06042FD0u },
    };
    (void)sys;
    struct obj_body *b = &obj->b;
    int i = 0;
    while (i > 0 ? springs[i - 1].next != obj->handler_id : obj->handler_id != 0x06042F30u)
        i++;
    b->vx += springs[i].wide;
    b->vy += springs[i].high;
    if ((springs[i].which ? b->vy : b->vx) == springs[i].until) {
        obj->handler_id = springs[i].next;
        if (i == 3)
            obj->handler = bonus_out_handler;
    }
    bonus_show(user, obj);
}

/* 0x06042EAC: hidden. A paraloop that only just misses it flashes. */
static void bonus_hidden_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    if (stage_paraloop_hit(sp, obj, 16) >= 0) {
        sfx_play(4, 1, 29);     /* 0x06042EF4 */
        obj->handler = bonus_spring_handler;
        obj->handler_id = 0x06042F30u;
    } else if (stage_paraloop_hit(sp, obj, 32) >= 0) {
        spawn_flash(sp);
    }
}

static void bonus_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    struct obj_body *b = &obj->b;
    b->work0[BONUS_KIND] = obj->handler_id == 0x06042E48u ? BIGGER_LOOPS :
                           obj->handler_id == 0x06042E5Cu ? CHIP_MAGNET : FULL_DASH;
    w0_set16(obj, BONUS_Y, (int16_t)(b->y >> 16));
    b->wing_turn = 0;
    w0_set16(obj, BOB_STEP, 0x400);
    w0_set16(obj, BOB_PHASE, 0);
    b->vx = b->vy = 0x2000;
    obj->handler = bonus_hidden_handler;
    obj->handler_id = 0x06042EACu;
}

/* ---- Breakable balls (0x0604332C): eight chips go round one, 19 pieces fly off it ---- */

#define PIECES          19
#define PIECE_MODELS    0x0608BFCCu
#define PIECE_OFFSETS   0x0608C018u   /* the first moves them all */
#define BALL_SHAPES     0x06043618u
#define PIECE_TICKS     60

/* A piece's fields: work0+0 its age; +2 which angles turn; +4 and +6 its speed along x
 * and z, whole units; +10 the object's yaw. (vx, vy, vz) is its offset from the object
 * and gfx its model; those that share words with others in the game have names here. */
#define PIECE_AGE   0
#define PIECE_TURNS 2
#define PIECE_VX    4
#define PIECE_VZ    6
#define PIECE_YAW   10
#define piece_scale work64
#define piece_grows work68
#define piece_vy    work72
#define PIECE_NO_RADIUS 0x80

/* 0x060436C0 */
static void fragment_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    int age = w0_s16(obj, PIECE_AGE);
    if (sp->gs.draw_pass) {
        if (!stage_drawing(sp) || (age <= 40 ? 0 : !(age & 1)))
            return;
        mtx_push(&sp->ms);
        mtx_translate(&sp->ms, b->x, b->y, b->z);
        mtx_rot_y(&sp->ms, w0_s16(obj, PIECE_YAW));
        mtx_translate(&sp->ms, math_fxmul(b->piece_scale, b->vx), math_fxmul(b->piece_scale, b->vy),
                      math_fxmul(b->piece_scale, b->vz));
        mtx_rot_x(&sp->ms, b->rot_x);
        mtx_rot_y(&sp->ms, b->rot_y);
        mtx_rot_z(&sp->ms, b->rot_z);
        if (b->work0[PIECE_TURNS] & PIECE_NO_RADIUS)
            stage_draw_model_points(sp, b->gfx, b->gouraud, NULL);
        else
            stage_draw_model(sp, b->gfx, 256, b->gouraud);
        mtx_pop(&sp->ms);
        return;
    }
    if (age == PIECE_TICKS) {
        obj_free(sys, obj);
        return;
    }
    w0_set16(obj, PIECE_AGE, (int16_t)(age + 1));
    b->piece_scale += b->piece_grows;
    if (b->work0[PIECE_TURNS] & 1)
        b->rot_x = (int16_t)(b->rot_x + 0x800);
    if (b->work0[PIECE_TURNS] & 2)
        b->rot_y = (int16_t)(b->rot_y + 0x800);
    b->rot_z = (int16_t)(b->rot_z + 0x800);
    b->x += w0_s16(obj, PIECE_VX) * 65536;
    b->z += w0_s16(obj, PIECE_VZ) * 65536;
    b->piece_vy += 0x8000;
    b->y += b->piece_vy;
}

void spawn_fragment(struct stage_play *sp, const struct obj_body *src, const struct vec3 *offset,
                    uint32_t model, int32_t growth, int first)
{
    struct obj_node *n = stage_spawn(sp, OBJ_LIST_EFFECT, fragment_handler, 0x060436C0u);
    uint32_t turns = stage_random(sp) & 7u;
    if (!n)
        return;
    n->b.x = src->x;
    n->b.y = src->y;
    n->b.z = src->z;
    n->b.vx = offset->x;
    n->b.vy = offset->y;
    n->b.vz = offset->z;
    n->b.gfx = model;
    n->b.piece_grows = growth;
    n->b.piece_scale = 0x10000;
    n->b.piece_vy = src->vy - (8 << 16);
    w0_set16(n, PIECE_VX, (int16_t)(src->vx >> 16));
    w0_set16(n, PIECE_VZ, (int16_t)(src->vz >> 16));
    w0_set16(n, PIECE_YAW, src->rot_y);
    n->b.work0[PIECE_TURNS] = (uint8_t)(turns | (first ? 0 : PIECE_NO_RADIUS));
    n->b.rot_x = src->rot_x;
    n->b.rot_z = src->rot_z;
    n->b.gouraud = src->gouraud;
}

/* The chips round a ball: work0[0..7] how far along each is, 0..111, there and back;
 * vx and vy the ball's course_pos and height, both offset; swing[] each one's height. */
#define ORBIT_CHIPS 8
#define ORBIT_REACH 56

static int32_t *orbit_swing(struct obj_body *b, int i)
{
    int32_t *pairs[] = { &b->work64, &b->work68, &b->work72, &b->work76 };
    return pairs[i];
}

/* 0x06043938 */
static void orbit_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (sp->gs.draw_pass) {
        for (int i = 0; i < ORBIT_CHIPS; i++) {
            int at = b->work0[i], pair = *orbit_swing(b, i / 2);
            int32_t s, c;
            math_sincos((uint32_t)(i & 1 ? pair : pair >> 16), &s, &c);
            b->course_pos = b->vx + (at > ORBIT_REACH ? 2 * ORBIT_REACH - at : at) * 65536;
            b->y = b->vy + math_fxmul(s, -(480 << 16));
            path_place_obj(&sp->path, obj);
            if (!stage_drawing(sp))
                continue;
            mtx_push(&sp->ms);
            mtx_translate(&sp->ms, b->x, b->y, b->z);
            stage_draw_billboard_unscaled(sp, b);
            mtx_pop(&sp->ms);
        }
        return;
    }
    for (int i = 0; i < ORBIT_CHIPS / 2; i++) {
        uint32_t v = (uint32_t)*orbit_swing(b, i);
        *orbit_swing(b, i) = (int32_t)(((v + 0x02000000u) & 0x7FFF0000u) | ((v + 0x200u) & 0x7FFFu));
    }
    for (int i = 0; i < ORBIT_CHIPS; i++)
        b->work0[i] = (uint8_t)(b->work0[i] + 1 == 2 * ORBIT_REACH ? 0 : b->work0[i] + 1);
    spr_anim_step(sp, obj, 0x06014076u);
}

/* 0x060438B4 */
static void orbit_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    obj->b.gfx = CHIP_FRAMES;
    obj->b.frame = 0;
    obj->b.anim_index = obj->b.anim_timer = 0;
    for (int i = 0; i < ORBIT_CHIPS; i++)
        obj->b.work0[i] = (uint8_t)(i * 2 * ORBIT_REACH / ORBIT_CHIPS);
    for (int i = 0; i < ORBIT_CHIPS / 2; i++)
        *orbit_swing(&obj->b, i) = (int32_t)(stage_random(user) & 0x7FFF7FFFu);
    obj->handler = orbit_handler;
    obj->handler_id = 0x06043938u;
}

static struct vec3 piece_offset(const uint8_t *p)
{
    return (struct vec3){ (int32_t)be32(p), (int32_t)be32(p + 4), (int32_t)be32(p + 8) };
}

/* .L06043488 */
static void ball_break(struct stage_play *sp, struct obj_sys *sys, struct obj_node *obj)
{
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    const uint8_t *models = gmem_at(&sp->mem, PIECE_MODELS, PIECES * 4);
    const uint8_t *offsets = gmem_at(&sp->mem, PIECE_OFFSETS, PIECES * 12);
    sfx_play(3, 1, 61);
    if (!(b->draw_flags & 16))      /* a dash goes straight through */
        reflect_flight(sp);
    pl->course_pos -= pl->vx * 8;
    b->vy = pl->vy;
    pl->y -= pl->vy * 4;
    struct path_sample from, to;    /* func_060437D4 */
    path_eval(&sp->path, pl->course, pl->course_pos, &from);
    path_eval(&sp->path, pl->course, pl->course_pos + pl->vx, &to);
    b->vx = to.x - from.x;
    b->vz = to.z - from.z;
    int32_t base = 0;
    for (int i = 0; i < PIECES && models && offsets; i++) {
        struct vec3 at = piece_offset(offsets + 12 * i);
        if (i == 0)
            base = at.y;
        else
            at.y += base;
        spawn_fragment(sp, b, &at, be32(models + 4 * i),
                       (int32_t)(stage_random(sp) & (i ? 0x1FFFu : 0x4FFFu)), i == 0);
    }
    for (int i = 0; i < ORBIT_CHIPS; i++) {
        struct obj_body chip = { .gfx = CHIP_FRAMES, .rot_x = 0x100 };
        chip.x = b->x + (int32_t)(stage_random(sp) & 0x7FFFFFu) - 0x3FFFFF;
        chip.y = b->y + (int32_t)(stage_random(sp) & 0x7FFFFFu) - 0x3FFFFF;
        chip.z = b->z + (int32_t)(stage_random(sp) & 0x7FFFFFu) - 0x3FFFFF;
        item_spawn_fly(sp, sys, &chip);
    }
    obj_free(sys, &sys->pool[w0_s16(obj, 0)]);
    stage_mark_consumed(sp, obj);
    obj_free(sys, obj);
}

/* 0x06043378. work0+0: the pool index of the chips' object. */
static void ball_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    struct obj_node *orbit = &sys->pool[w0_s16(obj, 0)];
    if (obj->spawn_slot && sp->spawn.slots[obj->spawn_slot - 1u].state < 0)
        obj_free(sys, orbit);       /* first: an object must be the last one it frees */
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    if (pl->work0[6]) {             /* the child */
        solid_collide(sp, obj, BALL_SHAPES, 0x10000, b->x, b->y, b->z, 4, b->rot_y, 0, NULL);
    } else if (sp->gs.stage != 6 || !pl->work0[7]) {
        if (b->draw_flags & 4) {    /* dashed into, or let go of */
            ball_break(sp, sys, obj);
            return;
        }
        touch_add(&sp->touch, obj, 90, TOUCH_RIDE | TOUCH_GRAB);
    }
    const uint8_t *models = gmem_at(&sp->mem, PIECE_MODELS, PIECES * 4);
    const uint8_t *offsets = gmem_at(&sp->mem, PIECE_OFFSETS, PIECES * 12);
    if (!stage_drawing(sp) || !models || !offsets)
        return;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_rot_y(&sp->ms, b->rot_y);
    struct vec3 at = piece_offset(offsets);
    mtx_translate(&sp->ms, at.x, at.y, at.z);
    stage_draw_model(sp, be32(models), 256, b->gouraud);
    for (int i = 1; i < PIECES; i++) {
        at = piece_offset(offsets + 12 * i);
        mtx_push(&sp->ms);
        mtx_translate(&sp->ms, at.x, at.y, at.z);
        stage_draw_model_points(sp, be32(models + 4 * i), b->gouraud, NULL);
        mtx_pop(&sp->ms);
    }
    mtx_pop(&sp->ms);
}

/* 0x0604332C */
static void ball_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct obj_node *orbit = stage_spawn(user, OBJ_LIST_EFFECT, orbit_init_handler, 0x060438B4u);
    if (!orbit)
        return;                     /* tried again on the next tick */
    orbit->b.vx = obj->b.course_pos - (28 << 16);
    orbit->b.vy = obj->b.y + (64 << 16);
    orbit->b.course = obj->b.course;
    w0_set16(obj, 0, (int16_t)(orbit - sys->pool));
    obj->handler = ball_handler;
    obj->handler_id = 0x06043378u;
}

/* ---- Number gates (0x060446CC) ----
 * NiGHTS takes a gate along, and each link made meanwhile counts it down. At nothing it
 * turns, two more panels come, and it bursts for 1000 points; if the link ends first, it
 * falls behind. */

#define GATE_NEAR       (54 << 16)
#define GATE_TICKS      255             /* to make the first link */
#define GATE_SHADING    0xADB8
#define DIGIT_SHADING   0x1FFC
#define NO_NUMBER       0xFFFFFFFFu     /* in gfx */
#define ANGLE_CLOSED    ((int16_t)0xCAAB)

enum gate_state { GATE_WAITS, GATE_TAKEN, GATE_COUNTS, GATE_TURNS, GATE_LEFT, GATE_BURSTS };

/* work0+4 the links when last seen; +6 its state; +7 its number at first; +8 its scale;
 * +13 ticks left to make a link. A panel has its gate's pool index at +0 instead.
 * anim_index says the gate is done, anim_timer counts the ticks of its last states;
 * (vx, vy) is how far it is from NiGHTS, turning by vz; rot_x is its number, 8.8. */
#define GATE_LINKS  4
#define GATE_STATE  6
#define GATE_COUNT  7
#define GATE_SCALE  8
#define GATE_TIME   13
#define gate_model  work64
#define gate_done   anim_index
#define gate_ticks  anim_timer

/* spr_build_number: up to three digits, 15 units apart, as gate_digits' only frame. */
static void write_gate_digits(struct stage_play *sp, unsigned n)
{
    const uint32_t parts = 0x06014486u;     /* the same digits as the HUD's, each by its offset */
    uint8_t *out = sp->gate_digits + 2;
    sp->gate_digits[1] = 2;
    for (int i = 0; i < 3 && (i == 0 || n); i++, n /= 10, out += 20) {
        const uint8_t *table = stage_mem(sp, parts, 20);
        const uint8_t *part = table ? stage_mem(sp, parts + be16(table + 2 * (n % 10)), 10) : NULL;
        if (!part)
            break;
        memcpy(out, part, 10);
        int x = (int16_t)be16(part + 2) - 15 * i;
        out[2] = (uint8_t)(x >> 8);
        out[3] = (uint8_t)x;
    }
    out[0] = out[1] = 0xFF;
}

/* .L06044832 */
static void gate_draw_model(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    if (!sp->draw || !sp->draw->zl)
        return;
    int32_t scale = w0_s32(obj, GATE_SCALE);
    b->gouraud = GATE_SHADING;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y - (16 << 16), b->z);
    mtx_scale(&sp->ms, scale, scale, scale);
    mtx_rot_y(&sp->ms, (int16_t)(b->rot_y + (sp->pl.flags & 1 ? 0x4000 : 0)));
    mtx_push(&sp->ms);
    mtx_rot_z(&sp->ms, b->rot_z);
    stage_draw_model(sp, (uint32_t)b->gate_model, 256, b->gouraud);
    mtx_pop(&sp->ms);
    mtx_rot_y(&sp->ms, (int16_t)0x8000);
    mtx_rot_z(&sp->ms, b->rot_z);
    stage_draw_model(sp, (uint32_t)b->gate_model, 256, b->gouraud);
    mtx_pop(&sp->ms);
}

/* .L060447BC */
static void gate_draw(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    if (!sp->gs.draw_pass)
        return;
    path_place_obj(&sp->path, obj);
    if (b->gfx != NO_NUMBER && stage_drawing(sp)) {
        write_gate_digits(sp, (uint8_t)(b->rot_x >> 8));
        b->gouraud = DIGIT_SHADING;
        mtx_push(&sp->ms);
        mtx_translate(&sp->ms, b->x, b->y - (16 << 16), b->z);
        /* The game means to turn to the camera first, but reads the angle from the sum of
         * two addresses, where there is nothing. */
        mtx_translate(&sp->ms, 0, 0, -(34 << 16));
        stage_draw_billboard_unscaled(sp, b);
        mtx_pop(&sp->ms);
    }
    gate_draw_model(sp, obj);
}

/* func_06044CF4: with NiGHTS, 64 units ahead or above at most. */
static void gate_follow(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    if (b->vx < 64 << 16)
        b->vx += 8 << 16;
    if (b->vy < 32 << 16)
        b->vy += 8 << 16;
    b->vz += 0x100;
    if (b->vz > 0x8000)
        b->vz = 0x8000;
    int32_t s, c;
    math_sincos_fx((int16_t)b->vz, &s, &c);
    b->course = pl->course;
    b->course_pos = pl->course_pos + math_fxmul(s, b->vx) + (32 << 16);
    b->y = pl->y + math_fxmul(c, b->vy);
}

/* 0x06044AF0, 0x06044B8C: a panel turns out of the gate, a little smaller, and stops
 * between the others. */
static void gate_panel_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    struct obj_node *gate = &sys->pool[w0_s16(obj, 0)];
    int second = obj->handler_id == 0x06044AF0u;
    int32_t size = second ? 0xCCCC : 0x9999;
    int16_t closed = second ? (int16_t)0xD556 : (int16_t)0xE000;
    if (gate->b.gate_done) {
        obj_free(sys, obj);
        return;
    }
    b->course_pos = gate->b.course_pos;     /* func_06044D5C */
    b->x = gate->b.x;
    b->y = gate->b.y;
    b->z = gate->b.z;
    b->vx = gate->b.vx;
    b->vy = gate->b.vy;
    if (w0_s32(obj, GATE_SCALE) != size) {
        int32_t scale = w0_s32(obj, GATE_SCALE) * 16;      /* func_06044DC0 */
        if (scale >= size) {
            b->work0[GATE_TIME] = 1;
            scale = size;
        }
        w0_set32(obj, GATE_SCALE, scale);
        path_place_obj(&sp->path, obj);
        gate_draw_model(sp, obj);           /* whether this tick draws or not */
        return;
    }
    b->rot_z = (int16_t)(b->rot_z - 0x800);
    if (b->rot_z <= closed)
        b->rot_z = closed;
    gate_draw(sp, obj);
}

/* 0x06044AD8, 0x06044B74 */
static void gate_panel_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    int second = obj->handler_id == 0x06044AD8u;
    obj->b.gate_model = second ? 0x0608A908 : 0x0608A91C;
    obj->handler = gate_panel_handler;
    obj->handler_id = second ? 0x06044AF0u : 0x06044B8Cu;
}

/* func_06044D80 */
static void gate_add_panel(struct stage_play *sp, struct obj_node *gate, uint32_t handler_id)
{
    struct obj_node *n = stage_spawn(sp, OBJ_LIST_EFFECT, gate_panel_init_handler, handler_id);
    gate->b.gfx = NO_NUMBER;
    if (!n)
        return;
    w0_set16(n, 0, (int16_t)(gate - sp->gs.objs.pool));
    w0_set32(n, GATE_SCALE, 0x10);
    n->b.gfx = NO_NUMBER;
    n->b.course = gate->b.course;
    n->b.course_pos = gate->b.course_pos;
    n->b.x = gate->b.x;
    n->b.y = gate->b.y + 0x5000;
    n->b.z = gate->b.z;
}

/* 0x06041B68: one of a burst's sparks. Only its height changes. */
static void burst_spark_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    int left = w0_s16(obj, 4) - 1;
    if (left <= 0) {
        obj_free(sys, obj);
        return;
    }
    w0_set16(obj, 4, (int16_t)left);
    b->vy += 0x2000;
    b->y += b->vy;
    spr_anim_step(sp, obj, 0x06013A8Cu);
    if (!stage_drawing(sp))
        return;
    stage_draw_billboard(sp, b);
}

/* 0x06041AA0: two sparks every other tick, from wherever the object with the pool index
 * at work0+0 is, even once that is another object. */
static void burst_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    int left = w0_s16(obj, 4) - 1;
    if (left <= 0) {
        obj_free(sys, obj);
        return;
    }
    w0_set16(obj, 4, (int16_t)left);
    if (sp->gs.tick_count & 1u)
        return;
    const struct obj_body *from = &sys->pool[w0_s16(obj, 0)].b;
    for (int i = 0; i < 2; i++) {
        struct obj_node *n = stage_spawn(sp, OBJ_LIST_EFFECT, burst_spark_handler, 0x06041B68u);
        int32_t speed = (int32_t)(stage_math_rand(sp) & 0x7FFFFu) + 0x40000;
        int32_t s1, c1, s2, c2;
        math_sincos_fx((int16_t)stage_math_rand(sp), &s1, &c1);
        math_sincos_fx((int16_t)stage_math_rand(sp), &s2, &c2);
        if (!n)
            continue;
        int32_t flat = math_fxmul(c1, speed);
        n->b.x = from->x;
        n->b.y = from->y;
        n->b.z = from->z;
        n->b.vx = math_fxmul(c2, flat);
        n->b.vy = -math_fxmul(s2, flat);
        n->b.vz = math_fxmul(s1, speed);
        w0_set16(n, 4, 32);
        n->b.gfx = SPARK_FRAMES;
        n->b.rot_x = 0x180;
    }
}

void spawn_burst(struct stage_play *sp, const struct obj_node *from, int ticks)
{
    struct obj_node *n = stage_spawn(sp, OBJ_LIST_EFFECT, burst_handler, 0x06041AA0u);
    if (!n)
        return;
    w0_set16(n, 0, (int16_t)(from - sp->gs.objs.pool));
    w0_set16(n, 4, (int16_t)ticks);
}

/* .L06044A54: the ticks of the gate's end. Returns 0 once it is gone. */
static int gate_burst(struct stage_play *sp, struct obj_sys *sys, struct obj_node *obj)
{
    gate_follow(sp, obj);
    switch (++obj->b.gate_ticks) {
    case 1: gate_add_panel(sp, obj, 0x06044AD8u); break;
    case 12: gate_add_panel(sp, obj, 0x06044B74u); break;
    case 23:
        sfx_play(3, 1, 71);     /* 0x06044BF2 */
        score_add(sp, 1000, 1);
        spawn_burst(sp, obj, 50);
        break;
    case 70: obj->b.gate_done = 1; break;
    case 71:
        stage_mark_collected(sp, obj);
        obj_free(sys, obj);
        return 0;
    }
    return 1;
}

static void gate_leave(struct obj_node *obj)
{
    obj->b.gate_ticks = 0;
    obj->b.vx = -(4 << 16);
    obj->b.vy = 4 << 16;
    obj->b.work0[GATE_STATE] = GATE_LEFT;
}

/* .L060449AC */
static void gate_count(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    gate_follow(sp, obj);
    int more = sp->score.links - w0_s16(obj, GATE_LINKS);
    w0_set16(obj, GATE_LINKS, sp->score.links);
    if (more <= 0)
        return;
    int left = (uint8_t)(b->rot_x >> 8) - more;
    b->work0[GATE_STATE] = GATE_COUNTS;
    b->rot_x = (int16_t)(left * 256);
    if (left <= 0) {
        b->rot_x = 0;
        b->gate_ticks = 0;
        b->work0[GATE_STATE] = GATE_TURNS;
    }
}

/* 0x06044770 */
static void number_gate_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    if (b->work0[GATE_STATE] == GATE_WAITS && spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    if (sp->gs.freeze) {
        gate_draw(sp, obj);
        return;
    }
    switch (b->work0[GATE_STATE]) {
    case GATE_WAITS: {
        if (stage_obj_near_player(sp, b->x, b->y, b->z, GATE_NEAR) != 0)
            break;
        w0_set16(obj, GATE_LINKS, sp->score.links);
        b->work0[GATE_TIME] = GATE_TICKS;
        int32_t along = path_dist(&sp->path, b->course, b->course_pos, pl->course, pl->course_pos);
        if (along == INT32_MAX)
            break;
        b->work0[GATE_STATE] = GATE_TAKEN;
        b->vx = along < 0 ? -along : along;
        b->vy = pl->y < b->y ? b->y - pl->y : pl->y - b->y;
        b->course = pl->course;
        sfx_play(3, 1, 70);     /* 0x0604493A */
        break;
    }
    case GATE_TAKEN:
        if (--b->work0[GATE_TIME] == 0)
            gate_leave(obj);
        else
            gate_count(sp, obj);
        break;
    case GATE_COUNTS:
        if (sp->score.link_time == 0)
            gate_leave(obj);
        else
            gate_count(sp, obj);
        break;
    case GATE_TURNS:
        gate_follow(sp, obj);
        b->rot_z = (int16_t)(b->rot_z - 0x800);
        if (b->rot_z <= ANGLE_CLOSED) {
            b->rot_z = ANGLE_CLOSED;
            b->work0[GATE_STATE] = GATE_BURSTS;
        }
        break;
    case GATE_LEFT:
        b->course_pos += 2 << 16;
        b->y -= 2 << 16;
        if (++b->gate_ticks == 40) {
            stage_mark_collected(sp, obj);
            obj_free(sys, obj);
            return;
        }
        break;
    case GATE_BURSTS:
        if (!gate_burst(sp, sys, obj))
            return;
        break;
    }
    gate_draw(sp, obj);
}

/* 0x060446CC */
static void number_gate_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    static const uint8_t digit_shading[8] = { 0x43, 0xEC, 0x43, 0xEC, 0x11, 0xA0, 0x11, 0xA0 };
    (void)sys;
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    b->work0[GATE_STATE] = GATE_WAITS;
    b->work0[GATE_COUNT] = (uint8_t)(b->rot_z >> 12 & 15);
    b->work0[GATE_TIME] = 0;
    b->gate_ticks = 0;
    w0_set32(obj, GATE_SCALE, 0x10000);
    b->rot_z = 0;
    b->vz = 0;
    b->gfx = GATE_DIGITS_ADDR;
    b->gate_model = 0x0608A8F4;
    memcpy(sp->tex.vram + DIGIT_SHADING * 8, digit_shading, sizeof digit_shading);
    obj->handler = number_gate_handler;
    obj->handler_id = 0x06044770u;
}

void object_textures(const struct stage_play *sp, void (*upload)(const struct tex_entry *))
{
    static const uint16_t sprites[][2] = { { 1, 10 }, { 14, 26 }, { 88, 94 }, { 99, 118 } };
    /* PCOMH's objects; from 385 on, the dream's own models (RD*PH). */
    static const uint16_t models[][2] = {
        { 215, 215 }, { 218, 229 }, { 235, 256 }, { 270, 308 }, { 354, 361 }, { 369, UINT16_MAX }
    };
    for (unsigned i = 0; i < 4; i++)
        for (unsigned id = sprites[i][0]; id <= sprites[i][1] && id <= sp->tex.n_sprite; id++)
            upload(&sp->tex.sprite[id - 1]);
    for (unsigned i = 0; i < 6; i++)
        for (unsigned id = models[i][0]; id <= models[i][1] && id <= sp->tex.n_model; id++)
            upload(&sp->tex.model[id - 1]);
    for (unsigned frame = 0; frame < 32; frame++)
        if (!stage_sprite_frame(sp, SPARK_FRAMES, frame, upload))
            break;
    stage_sprite_frame(sp, 0x06014CFAu, 0, upload);     /* the hoops' lights */
    if (sp->gs.stage == 8)
        stage_sprite_frame(sp, 0x060BB4BCu, 0, upload); /* Soft Museum's flowers */
}

/* ---- Swinging points (0x06041D48): something to take hold of and spin on ----
 * work0+0: ticks until it can be held again. */

/* 0x06041D52 */
static void swing_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    int wait = w0_s16(obj, 0);
    if (obj->b.draw_flags & 2)      /* held */
        w0_set16(obj, 0, 90);
    else if (wait)
        w0_set16(obj, 0, (int16_t)(wait - 1));
    else
        touch_add(&sp->touch, obj, 40, 1);
}

static void swing_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    w0_set16(obj, 0, 0);
    obj->handler = swing_handler;
    obj->handler_id = 0x06041D52u;
    swing_handler(sys, obj, user);
}

/* ---- Switches (0x06043AC0): a flag that turns once when flown past, and changes something
 * elsewhere in the dream ----
 * What each has switched is in sp->switches, 0 or SWITCH_ON. Splash Garden's goes back by
 * itself (PRG4P 0x060BDD18). */

#define SWITCH_ON       4
#define SWITCH_NEAR     0       /* the player hasn't left since turning it */
#define SWITCH_INDEX    1
#define SWITCH_GLOW     2       /* 0-15: its shading there and back */
#define SWITCH_ANGLE    4
#define SWITCH_TURN     6

#define SWITCH_POST     0x0608C718u
#define SWITCH_FLAG     0x0608CB94u
/* Three shadings of 60 tables: off, and the two it glows between when on. */
#define SHADING_OFF     0x0608CBA8u
#define SHADING_ON      0x0608CD88u
#define SHADING_GLOW    0x0608CF68u
#define SHADING_WORDS   240

static void switch_handler(struct obj_sys *sys, struct obj_node *obj, void *user);

static uint8_t *switch_state(struct stage_play *sp, const struct obj_node *obj)
{
    return &sp->switches[obj->b.work0[SWITCH_INDEX] & 7u];
}

/* func_06043EF4: to VRAM, t eighths of the way to SHADING_ON. */
static void switch_shade(struct stage_play *sp, uint32_t from, unsigned t)
{
    const uint8_t *a = gmem_at(&sp->mem, SHADING_ON, SHADING_WORDS * 2);
    const uint8_t *b = gmem_at(&sp->mem, from, SHADING_WORDS * 2);
    if (!a || !b || !sp->tex.vram)
        return;
    uint8_t *to = sp->tex.vram + 0x1F4A * 8;
    for (int i = 0; i < SHADING_WORDS; i++, a += 2, b += 2, to += 2) {
        unsigned x = be16(a), y = be16(b), out = 0;
        for (unsigned mask = 0x1F; mask <= 0x7C00; mask <<= 5)
            out |= ((x & mask) * t + (y & mask) * (8 - t)) >> 3 & mask;
        to[0] = (uint8_t)(out >> 8);
        to[1] = (uint8_t)out;
    }
}

/* .L06043B94: every fourth tick, and only one switch in a tick. Returns the next step, or
 * -1 when it isn't time. */
static int switch_glow(struct stage_play *sp, struct obj_node *obj)
{
    if (!(sp->gs.tick_count & 2u) || sp->switch_tick == sp->gs.tick_count)
        return -1;
    sp->switch_tick = sp->gs.tick_count;
    int step = (obj->b.work0[SWITCH_GLOW] + 1) & 15;
    obj->b.work0[SWITCH_GLOW] = (uint8_t)step;
    return step;
}

/* .L06043B1A */
static void switch_show(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    int on = *switch_state(sp, obj) != 0;
    if (!sp->gs.draw_pass) {
        unsigned stage = sp->gs.stage;
        int step = on && stage != 5 && stage != 12 && stage != 14 ? switch_glow(sp, obj) : -1;
        if (step >= 0)
            switch_shade(sp, SHADING_GLOW, (unsigned)(step > 8 ? 16 - step : step));
        return;
    }
    b->gouraud = on ? 0x1F4A : 0x1F86;
    if (!stage_drawing(sp))
        return;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_rot_y(&sp->ms, b->rot_y);
    mtx_translate(&sp->ms, -82 * 0x10000, 0, 0);
    stage_draw_model(sp, SWITCH_POST, 256, b->gouraud);
    mtx_rot_y(&sp->ms, w0_s16(obj, SWITCH_ANGLE));
    stage_draw_model_points(sp, SWITCH_FLAG, b->gouraud, NULL);
    mtx_pop(&sp->ms);
}

/* 0x060BDE1C: Splash Garden's, on until it has glowed once. */
static void switch_on_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    if (sp->gs.draw_pass) {
        switch_show(sp, obj);
        return;
    }
    int step = switch_glow(sp, obj);
    if (step < 0)
        return;
    if (!step) {
        *switch_state(sp, obj) = 0;
        obj->handler = switch_handler;
        obj->handler_id = 0x060BDD48u;
    }
    switch_shade(sp, SHADING_OFF, (unsigned)(step > 8 ? 16 - step : step));
}

/* 0x06043C9C, 0x060BDDD8 */
static void switch_turn_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    int16_t angle = (int16_t)(w0_s16(obj, SWITCH_ANGLE) + w0_s16(obj, SWITCH_TURN));
    w0_set16(obj, SWITCH_ANGLE, angle);
    if (!angle && obj->handler_id == 0x060BDDD8u) {
        *switch_state(sp, obj) = SWITCH_ON;
        obj->b.work0[SWITCH_GLOW] = 8;
        obj->handler = switch_on_handler;
        obj->handler_id = 0x060BDE1Cu;
    } else if (!angle) {
        *switch_state(sp, obj) ^= SWITCH_ON;
        obj->handler = switch_handler;
        obj->handler_id = 0x06043AF0u;
    }
    switch_show(sp, obj);
}

/* 0x06043AF0, 0x060BDD48 */
static void switch_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    int garden = obj->handler_id == 0x060BDD48u;
    if (stage_obj_near_player(sp, b->x, b->y, b->z, 32 << 16) < 0) {
        b->work0[SWITCH_NEAR] = 0;
    } else if (b->work0[SWITCH_NEAR] != 1 && (garden || sp->gs.stage != 10 || !*switch_state(sp, obj))) {
        sfx_play(3, 3, sp->gs.stage == 4 || sp->gs.stage == 10 ? 5 : 6);    /* 0x06043C2A, 0x06043C50, 0x060BDD9A */
        b->work0[SWITCH_NEAR] = 1;
        w0_set16(obj, SWITCH_TURN, sp->pl_obj->b.vx >= 0 ? -0x1000 : 0x1000);
        obj->handler = switch_turn_handler;
        obj->handler_id = garden ? 0x060BDDD8u : 0x06043C9Cu;
    }
    switch_show(sp, obj);
}

/* 0x06043AC0, 0x060BDD18 */
static void switch_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    struct obj_body *b = &obj->b;
    b->work16 = (int16_t)(SWITCH_POST >> 16);
    b->color = (uint16_t)SWITCH_POST;
    b->vz = (int32_t)SWITCH_FLAG;       /* where the game keeps it */
    w0_set32(obj, 0, 0);
    w0_set16(obj, SWITCH_ANGLE, 0);
    b->work0[SWITCH_INDEX] = (uint8_t)((uint32_t)(int32_t)b->rot_x >> 12);
    obj->handler = switch_handler;
    obj->handler_id = obj->handler_id == 0x060BDD18u ? 0x060BDD48u : 0x06043AF0u;
}

int object_bind(const struct stage_play *sp, struct obj_node *obj)
{
    switch (obj->handler_id) {
    case 0x060BDD18u:
        if (sp->gs.stage != 6)
            return 0;               /* another overlay's */
        /* fall through */
    case 0x06043AC0u: obj->handler = switch_init_handler; return 1;
    case 0x06041D48u: obj->handler = swing_init_handler; return 1;
    case 0x06042E48u:
    case 0x06042E5Cu:
    case 0x06042E70u: obj->handler = bonus_init_handler; return 1;
    case 0x0604332Cu: obj->handler = ball_init_handler; return 1;
    case 0x060446CCu: obj->handler = number_gate_init_handler; return 1;
    default: return 0;
    }
}
