/* Blue chips and yellow stars, lying about, hidden and flying to the player
 * (asm/game/06042850.s, 06042AEC.s). */
#include "stage_internal.h"

#include "be.h"
#include "sfx.h"

#define CHIP_SCRIPT 0x06014076u
#define STAR_FRAMES 0x06013DD4u
#define STAR_SCRIPT 0x06013F84u

/* work0 of an item that didn't come from a placement: +1 what it is, +6 its ticks. */
#define ITEM_KIND   1
#define ITEM_TICKS  6
#define SCATTERED   2       /* blinks */

/* An item in flight: what it turns about (3 bits), its turning and what that gains; in
 * work64 the way there, high half, and its step; then where it set out, from the player. */
#define FLY_AXES    0
#define FLY_GAIN    2
#define FLY_SPIN    4
#define FLY_THERE   0x4000

static int is_star(const struct obj_body *b)
{
    return b->gfx == STAR_FRAMES;
}

/* func_060429B4 */
static void chip_credit(struct stage_play *sp)
{
    score_link(sp, 10, 1);
    if (sp->chips_held < 99u) sp->chips_held++;
}

/* func_060429B4, func_06042CA0 */
static void item_credit(struct stage_play *sp, int star)
{
    if (star) {
        score_link(sp, 10, 1);
        if (sp->stars_held < 255u) sp->stars_held++;
        sfx_play(4, 1, 22);     /* 0x06042AD0, 0x06042BF0 */
    } else {
        chip_credit(sp);
        sfx_play(5, 1, 15);     /* 0x06042D0E, 0x06042974, 0x060416E8 */
    }
}

/* func_06042D30: closes in on the player along a cosine curve; draws every other tick. */
static void item_fly_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    if (sp->gs.draw_pass) {
        spr_anim_step(sp, obj, (uint32_t)(uint16_t)b->work16 << 16 | b->color);
        if (!stage_drawing(sp))
            return;
        mtx_push(&sp->ms);
        mtx_translate(&sp->ms, pl->x, pl->y, pl->z);
        if (b->work0[FLY_AXES] & 1) mtx_rot_x(&sp->ms, b->rot_y);
        if (b->work0[FLY_AXES] & 2) mtx_rot_y(&sp->ms, b->rot_y);
        if (b->work0[FLY_AXES] & 4) mtx_rot_z(&sp->ms, b->rot_y);
        mtx_translate(&sp->ms, b->vx, b->vy, b->vz);
        stage_draw_sprite(sp, b);
        mtx_pop(&sp->ms);
        return;
    }
    int phase = b->work64 >> 16;
    if (phase > FLY_THERE) {
        item_credit(sp, is_star(b));
        obj_free(sys, obj);
        return;
    }
    uint16_t step = (uint16_t)b->work64;
    phase += step;
    b->work64 = (int32_t)((uint32_t)phase << 16 | step);
    int32_t s, c;
    math_sincos((int16_t)phase, &s, &c);
    b->vx = math_fxmul(c * 4, b->work68);
    b->vy = math_fxmul(c * 4, b->work72);
    b->vz = math_fxmul(c * 4, b->work76);
    b->x = pl->x + b->vx;
    b->y = pl->y + b->vy;
    b->z = pl->z + b->vz;
    int spin = w0_s16(obj, FLY_SPIN);
    if (spin > -0x5FF && spin < 0x5FF) {
        spin += w0_s16(obj, FLY_GAIN);
        w0_set16(obj, FLY_SPIN, (int16_t)spin);
    }
    b->rot_y = (int16_t)(b->rot_y + spin);
}

/* func_060429E0, then 0x06042A90 or 0x06042CC8. slowest is one less than a power of 2. */
static struct obj_node *spawn_fly(struct stage_play *sp, const struct obj_body *src, int star, uint32_t slowest)
{
    struct obj_node *n = stage_spawn(sp, OBJ_LIST_EFFECT, item_fly_handler, 0x06042D30u);
    if (!n)
        return NULL;
    const struct obj_body *pl = &sp->pl_obj->b;
    struct obj_body *b = &n->b;
    uint32_t script = star ? STAR_SCRIPT : CHIP_SCRIPT;
    b->gfx = star ? STAR_FRAMES : CHIP_FRAMES;
    b->rot_x = star ? 0x180 : 0x100;
    b->gouraud = star ? 0x1B04 : 0;
    b->work16 = (int16_t)(script >> 16);
    b->color = (uint16_t)script;
    b->frame = src->frame;
    b->anim_index = src->anim_index;
    b->anim_timer = src->anim_timer;
    b->work0[FLY_AXES] = pl->work0[6] ? 2 : (uint8_t)(stage_random(sp) & 7u);
    b->work0[ITEM_KIND] = 1;
    w0_set16(n, FLY_GAIN, (int16_t)((int)(stage_random(sp) & 0x1FFu) - 255));
    b->work64 = (int32_t)((stage_random(sp) & slowest) + slowest);
    b->x = src->x;
    b->y = src->y;
    b->z = src->z;
    b->work68 = src->x - pl->x;
    b->work72 = src->y - pl->y;
    b->work76 = src->z - pl->z;
    return n;
}

void item_spawn_fly(struct stage_play *sp, struct obj_sys *sys, const struct obj_body *src)
{
    (void)sys;
    spawn_fly(sp, src, is_star(src), 0x1FF);
}

void item_throw(struct stage_play *sp, const struct obj_body *from, int star)
{
    struct obj_node *n = spawn_fly(sp, from, star, 0xFF);
    if (!n)
        return;
    n->b.frame = 0;
    n->b.anim_index = n->b.anim_timer = 0;
    n->b.work64 |= 0x1000 << 16;        /* some way to the player already */
}

void item_draw(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    if (!sp->gs.draw_pass || (b->work0[ITEM_KIND] == SCATTERED && (w0_s16(obj, ITEM_TICKS) & 2)))
        return;
    spr_anim_step(sp, obj, is_star(b) ? STAR_SCRIPT : CHIP_SCRIPT);
    if (!stage_drawing(sp))
        return;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    if (is_star(b))
        stage_draw_sprite(sp, b);
    else
        stage_draw_billboard_unscaled(sp, b);
    mtx_pop(&sp->ms);
}

/* 0x06042898 and on: a paraloop round it, or the chip magnet, makes it fly to the player;
 * touching it takes it at once. */
static void item_lie(struct stage_play *sp, struct obj_sys *sys, struct obj_node *obj)
{
    const struct obj_body *b = &obj->b;
    int star = is_star(b);
    int magnet = sp->live.attract_ticks || sp->pl_obj->b.work0[7] != 0;
    int fly = magnet ? stage_obj_near_player(sp, b->x, b->y, b->z, 64 << 16) >= 0
                     : stage_paraloop_hit(sp, obj, star ? 48 : 16) >= 0;
    int touched = !magnet && !fly && stage_obj_near_player(sp, b->x, b->y, b->z, 32 << 16) >= 0;
    if (fly)
        item_spawn_fly(sp, sys, b);
    else if (touched)
        item_credit(sp, star);
    item_draw(sp, obj);
    if (fly || touched) {
        if (!b->work0[ITEM_KIND])
            stage_mark_collected(sp, obj);
        obj_free(sys, obj);
    }
}

/* 0x06042868 and 0x06042B70 */
void item_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (!spawn_check_despawn(&sp->spawn, sys, obj))
        item_lie(sp, sys, obj);
}

/* ---- Chips that spill (0x060414B4) ----
 * Only the child can have them. ITEM_KIND is -1 while they rise, 0 as they fall and 1 where
 * they lie; +2 is how many bounces are left. */

#define ITEM_BOUNCES 2
#define SPILL_LYING  900        /* ticks they lie there, blinking for the last second */

/* 0x06041774 */
static void spilled_lying_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    int left = w0_s16(obj, ITEM_TICKS) - 1;
    if (left < 0) {
        obj_free(sys, obj);
        return;
    }
    w0_set16(obj, ITEM_TICKS, (int16_t)left);
    if (left < 60)
        obj->b.work0[ITEM_KIND] = SCATTERED;
    item_lie(user, sys, obj);
}

/* How high the middle of a chip lies at (x, z). */
static int32_t spill_floor(const struct stage_play *sp, const struct obj_body *b, int32_t x, int32_t z)
{
    int32_t floor, ceiling;
    ground_height(&sp->ground, x, z, b->y, &ceiling, &floor);
    return floor - (16 << 16);
}

/* The ground there swallows chips: 0x060259D4 has each stage's classes of ground. */
static int spill_sinks(const struct stage_play *sp, const struct obj_body *b)
{
    uint32_t surface = ground_surface(&sp->ground, b->x, b->z, b->y) & 0xFFu;
    const uint8_t *classes = gmem_at(&sp->mem, 0x060259D4u + (sp->gs.stage & 14u) * 2u, 4);
    const uint8_t *class = classes ? stage_mem(sp, be32(classes) + surface, 1) : NULL;
    return class && *class == 1;
}

/* math_atan2, all of 0..0xFFFF. For no direction at all the divider overflows, and the
 * game reads the word before its table of angles. */
static int32_t spill_angle(int32_t x, int32_t y)
{
    return x || y ? (uint16_t)math_atan2(x, y) : 0x3FFF;
}

static void turn_xz(struct vec3 *v, int16_t angle)
{
    int32_t s, c, x = v->x;
    math_sincos_fx(angle, &s, &c);
    v->x = math_fxmul(x, c) - math_fxmul(v->z, s);
    v->z = math_fxmul(v->z, c) + math_fxmul(x, s);
}

static void turn_xy_back(struct vec3 *v, int16_t angle)
{
    int32_t s, c, x = v->x;
    math_sincos_fx(angle, &s, &c);
    v->x = math_fxmul(x, c) + math_fxmul(v->y, s);
    v->y = math_fxmul(v->y, c) - math_fxmul(x, s);
}

/* 0x060415CC: off the slope of the ground 8 units along x and z, keeping three quarters of
 * the speed. The chip leaves half-way between where it was going and where the slope faces. */
static void spill_bounce(const struct stage_play *sp, struct obj_body *b)
{
    const int32_t step = 8 << 16;
    int32_t up_x = spill_floor(sp, b, b->x + step, b->z) - b->y;
    int32_t up_z = spill_floor(sp, b, b->x, b->z + step) - b->y;
    struct vec3 normal = { math_fxmul(up_x, step), -math_fxmul(step, step), math_fxmul(step, up_z) };
    struct vec3 v = { b->vx, b->vy, b->vz };
    int32_t going = spill_angle(v.x, v.z), facing = spill_angle(normal.x, normal.z);
    turn_xz(&normal, (int16_t)-facing);
    int16_t slope = (int16_t)(0x4000 - spill_angle(normal.x, normal.y));
    turn_xz(&v, (int16_t)-going);
    turn_xy_back(&v, (int16_t)-slope);
    v.y = -v.y;
    turn_xy_back(&v, slope);
    turn_xz(&v, (int16_t)((facing + going) >> 1));
    b->vx = math_fxmul(v.x, 0xC000);
    b->vy = math_fxmul(v.y, 0xC000);
    b->vz = math_fxmul(v.z, 0xC000);
}

/* 0x060414E0 */
static void spilled_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (!sp->pl_obj->b.work0[6]) {
        obj_free(sys, obj);
        return;
    }
    if (sp->gs.freeze) {
        item_draw(sp, obj);
        return;
    }
    b->vy += 0x1C00;
    if (b->vy >= 0)
        b->work0[ITEM_KIND] = 0;
    b->x += b->vx;
    b->z += b->vz;
    int32_t floor = spill_floor(sp, b, b->x, b->z);
    if (b->y + b->vy < floor) {
        b->y += b->vy;
    } else {
        b->y = floor;
        int sinks = spill_sinks(sp, b), left = (int8_t)b->work0[ITEM_BOUNCES] - 1;
        if (sinks || left < 0) {
            if (!sinks)
                w0_set16(obj, ITEM_TICKS, SPILL_LYING);
            w0_set32(obj, 0, 0);
            b->rot_y = b->rot_z = 0;
            b->work0[ITEM_KIND] = 1;
            obj->handler = spilled_lying_handler;
            obj->handler_id = 0x06041774u;
            spilled_lying_handler(sys, obj, user);
            return;
        }
        b->work0[ITEM_BOUNCES] = (uint8_t)left;
        spill_bounce(sp, b);
    }
    if (!b->work0[ITEM_KIND] && stage_obj_near_player(sp, b->x, b->y, b->z, 32 << 16) >= 0) {
        item_credit(sp, 0);
        obj_free(sys, obj);
    } else if (stage_paraloop_hit(sp, obj, 16) >= 0) {
        chip_credit(sp);
        sfx_play(3, 1, 16);     /* 0x06041738 */
        obj_free(sys, obj);
    } else {
        item_draw(sp, obj);
    }
}

/* 0x060414B4 */
static void spilled_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    obj->b.gfx = CHIP_FRAMES;
    obj->b.gouraud = 0x1B04;
    obj->b.rot_x = 0x100;
    obj->b.work0[ITEM_KIND] = (uint8_t)-1;
    obj->b.work0[ITEM_BOUNCES] = 4;
    obj->handler = spilled_handler;
    obj->handler_id = 0x060414E0u;
}

void item_spill(struct stage_play *sp, const struct obj_body *from)
{
    struct obj_node *n = stage_spawn(sp, OBJ_LIST_EFFECT, spilled_init_handler, 0x060414B4u);
    if (!n)
        return;
    int32_t s, c;
    math_sincos_fx((int16_t)stage_math_rand(sp), &s, &c);
    n->b.x = from->x;
    n->b.y = from->y;
    n->b.z = from->z;
    n->b.vx = math_fxmul(c, 0x8000);
    n->b.vy = -0x48000;
    n->b.vz = math_fxmul(s, 0x8000);
}

void item_spill_all(struct stage_play *sp)
{
    enum { MOST = 50, WAYS = 0x06041450, WAY_SIZE = 12 };   /* rows of turn, speed and rise */
    const struct obj_body *pl = &sp->pl_obj->b;
    int n = sp->chips_held < MOST ? sp->chips_held : MOST;
    int16_t yaw = 0;
    uint32_t at = WAYS;
    sfx_play(4, 1, 35);         /* 0x06041396 */
    sp->score.points = 0;
    sp->chips_held = 0;
    for (; n > 0; n--, at += WAY_SIZE) {
        const uint8_t *way = stage_mem(sp, at, WAY_SIZE);
        if (way && (int32_t)be32(way) < 0)
            way = stage_mem(sp, at = WAYS, WAY_SIZE);
        struct obj_node *chip = way ? stage_spawn(sp, OBJ_LIST_EFFECT, spilled_init_handler, 0x060414B4u) : NULL;
        if (!chip)
            return;
        int32_t s, c, speed = (int32_t)be32(way + 4), rise = (int32_t)be32(way + 8);
        yaw = (int16_t)(yaw + (int32_t)be32(way));
        math_sincos_fx(yaw, &s, &c);
        chip->b.x = pl->x;
        chip->b.y = pl->y;
        chip->b.z = pl->z;
        chip->b.vx = math_fxmul(c, speed);
        chip->b.vz = math_fxmul(s, speed);
        chip->b.vy = rise + (rise >> 2);
    }
}

/* 0x06042850 and 0x06042B50 */
static void item_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    int star = obj->handler_id == 0x06042B50u;
    w0_set16(obj, 0, 0);
    obj->b.gfx = star ? STAR_FRAMES : CHIP_FRAMES;
    if (star)
        obj->b.rot_x = 0x180;
    obj->handler = item_handler;
    obj->handler_id = star ? 0x06042B70u : 0x06042868u;
}

/* 0x06042AEC: a chip that a paraloop has to find. One that only just misses it flashes. */
static void hidden_chip_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    if (stage_paraloop_hit(sp, obj, 16) >= 0) {
        obj->handler = item_init_handler;
        obj->handler_id = 0x06042850u;
    } else if (stage_paraloop_hit(sp, obj, 32) >= 0) {
        spawn_flash(sp);
    }
}

int item_bind(struct obj_node *obj)
{
    switch (obj->handler_id) {
    case 0x06042850u:
    case 0x06042B50u: obj->handler = item_init_handler; return 1;
    case 0x06042AECu: obj->handler = hidden_chip_handler; return 1;
    case 0x060414B4u: obj->handler = spilled_init_handler; return 1;    /* only the tests place one */
    }
    return 0;
}
