/* The enemies found in one dream only: each dream has its own. */
#include "enemies.h"

#include <string.h>

#include "be.h"
#include "sfx.h"

/* A point of the sine curve, 2.14; a circle is 256 steps. */
static int32_t wave(int step)
{
    int32_t sn, cs;
    math_sincos((int16_t)(uint16_t)((unsigned)step << 8), &sn, &cs);
    return sn;
}

static int32_t min32(int32_t a, int32_t b) { return a < b ? a : b; }

/* ---- Spring Valley (PRG1P 0x060B9C60) ----
 * It hangs in the air, and swells up as the player comes near. Then it pushes them off, and
 * who runs into it is taken along by it while it shrinks. Spores come off it all the time. */

#define HOVER_LEVEL  4      /* obj+4 (s32): the height it bobs about */
#define HOVER_BOB    8
#define HOVER_STATE  10     /* obj+10: enum hover_state, times four */
#define HOVER_MARE   11
#define HOVER_BLINK  12     /* obj+12: ticks until its next colour; obj+13: which, times two */
/* vy's halves: the ticks left, and its size, 8.8; vz's bytes: which way it faces, a count
 * down, and how hard it takes the player along in x and y. */
enum hover_state { HOVERING, HOVER_HUNT, HOVER_EAT, SWELLING, SWOLLEN, SHRINKING, HOVER_HELD, HOVER_FED, HOVER_TURN };

#define HOVER_COLOURS 0x060B803C
#define HOVER_SMALL (20 << 8)
#define HOVER_BIG (40 << 8)

static int32_t set_half(int32_t v, int low, int16_t half)
{
    return low ? (int32_t)(((uint32_t)v & 0xFFFF0000u) | (uint16_t)half)
               : (int32_t)(((uint32_t)(uint16_t)half << 16) | ((uint32_t)v & 0xFFFFu));
}
static int hover_ticks(const struct obj_body *b) { return b->vy >> 16; }
static int hover_size(const struct obj_body *b) { return (int16_t)b->vy; }
static void hover_set_size(struct obj_body *b, int size) { b->vy = set_half(b->vy, 1, (int16_t)size); }
static void hover_shrink(struct obj_body *b, int by)
{
    int size = hover_size(b) - by;
    hover_set_size(b, size > HOVER_SMALL ? size : HOVER_SMALL);
}

static int8_t vz_byte(const struct obj_body *b, int i) { return (int8_t)((uint32_t)b->vz >> (24 - 8 * i)); }
static void vz_set_byte(struct obj_body *b, int i, int v)
{
    int shift = 24 - 8 * i;
    b->vz = (int32_t)(((uint32_t)b->vz & ~(0xFFu << shift)) | (uint32_t)(uint8_t)v << shift);
}
enum { FACES_RIGHT, SPORE_COUNT, TAKE_X, TAKE_Y };

static int hover_count_down(struct obj_body *b)
{
    b->vy = set_half(b->vy, 0, (int16_t)(hover_ticks(b) - 1));
    return hover_ticks(b);
}

static void hover_state(struct obj_node *obj, enum hover_state state, int ticks)
{
    obj->b.work0[HOVER_STATE] = (uint8_t)(4u * state);
    obj->b.anim_index = obj->b.anim_timer = 0;
    obj->b.vy = set_half(obj->b.vy, 0, (int16_t)ticks);
}

/* The same picture for it and its spores, at the size it has: the game writes the corners
 * into its sprites. inset is how much closer the far corners are. */
static void hover_picture(const struct stage_play *sp, struct obj_body *b, int size, int inset, uint8_t out[24])
{
    if ((int8_t)--b->work0[HOVER_BLINK] <= 0) {
        b->work0[HOVER_BLINK + 1] = (b->work0[HOVER_BLINK + 1] + 2) & 6;
        b->work0[HOVER_BLINK] = 12;
    }
    memset(out, 0xFF, 24);
    const uint8_t *frames = stage_sprite_frame(sp, b->gfx, (uint16_t)b->frame, NULL);
    const uint8_t *colour = stage_mem(sp, HOVER_COLOURS + b->work0[HOVER_BLINK + 1], 2);
    if (!frames || !colour)
        return;
    memcpy(out + 2, frames + be16(frames + 2 * (uint16_t)b->frame), 20);
    memcpy(out + 2, colour, 2);
    const int16_t place[][2] = {
        {2, (int16_t)-(-size >> 2)}, {4, (int16_t)(-size >> 2)},
        {12, (int16_t)(size - inset)}, {14, (int16_t)-size}, {16, (int16_t)(-size - inset)}, {18, (int16_t)size},
    };
    out[0] = 0;
    out[1] = 2;
    for (unsigned i = 0; i < sizeof place / sizeof place[0]; i++) {
        out[2 + place[i][0]] = (uint8_t)((uint16_t)place[i][1] >> 8);
        out[3 + place[i][0]] = (uint8_t)place[i][1];
    }
}

/* PRG1P 0x060BA712, 0x060BA754: a spore. */
static void spore_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (!sp->gs.freeze) {
        if (hover_count_down(b) < 0) {
            obj_free(sys, obj);
            return;
        }
        spr_anim_step(sp, obj, 0x060B802A);
        int size = hover_size(b) - 14;
        hover_set_size(b, size < 15 ? 15 : size);
        for (int axis = 0; axis < 2; axis++) {      /* along the course and up, ever faster */
            int v = vz_byte(b, 1 + axis);
            if (!v)
                continue;
            v += v > 0 ? 1 : -1;
            vz_set_byte(b, 1 + axis, v);
            if (axis == 0)
                b->course_pos += v * 256;
            else
                w0_set32(obj, HOVER_LEVEL, w0_s32(obj, HOVER_LEVEL) + v * 256);
        }
    }
    if (!sp->gs.draw_pass)
        return;
    uint8_t picture[24];
    hover_picture(sp, b, (uint16_t)hover_size(b) >> 8, 0, picture);
    path_place_obj(&sp->path, obj);
    if (!stage_drawing(sp))
        return;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    stage_draw_picture_unscaled(sp, b, picture);
    /* four more, each further off from the one before it */
    for (int i = 0; i < 4; i++) {
        int shift = 24 - 8 * i, v = (int8_t)((uint32_t)b->vx >> shift) + 1;
        b->vx = (int32_t)(((uint32_t)b->vx & ~(0xFFu << shift)) | (uint32_t)(uint8_t)v << shift);
        int32_t d = v * 0x4000;
        mtx_translate(&sp->ms, d, i & 2 ? -d : d, i & 1 ? -d : d);
        stage_draw_picture_unscaled(sp, b, picture);
    }
    mtx_pop(&sp->ms);
}

static void spore_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct obj_body *b = &obj->b;
    b->gfx = 0x060B70AC;
    b->rot_x = 0x100;
    b->gouraud = 0x1B04;
    w0_set32(obj, HOVER_LEVEL, b->y);
    b->vy = (int32_t)(120u << 16 | 10u << 8);
    b->vx = (int32_t)stage_math_rand(user);
    obj->handler = spore_handler;
    obj->handler_id = 0x060BA754;
}

static struct obj_node *spawn_spore(struct stage_play *sp, const struct obj_body *at, const struct obj_body *from)
{
    struct obj_node *s = stage_spawn(sp, OBJ_LIST_EFFECT, spore_init, 0x060BA712);
    if (s) {
        s->b.x = at->x;
        s->b.y = at->y;
        s->b.z = at->z;
        s->b.course_pos = at->course_pos;
        s->b.course = at->course;
        s->b.color = from->color & 0xFF00u;
    }
    return s;
}

/* 0x060BA5E0: spores from its rear. */
static void hover_shed(struct stage_play *sp, const struct obj_node *obj, int n)
{
    const struct obj_body *b = &obj->b;
    while (n--) {
        struct obj_node *s = spawn_spore(sp, b, b);
        int32_t r = (int32_t)stage_math_rand(sp);
        if (!s)
            continue;
        int32_t rear = (int32_t)((uint32_t)hover_size(b) << 8 >> 1);
        s->b.y += (int16_t)r * 48 - rear;
        s->b.course_pos += (r >> 16) * 48 + (vz_byte(b, FACES_RIGHT) ? -rear : rear);
        vz_set_byte(&s->b, 1, (int8_t)(r >> 8) >> 1);
        vz_set_byte(&s->b, 2, (int8_t)(r >> 16) >> 1);
    }
}

/* 0x060BA68E: from where the player is. */
static void hover_shake_off(struct stage_play *sp, const struct obj_node *obj, int n)
{
    while (n--) {
        struct obj_node *s = spawn_spore(sp, &sp->pl_obj->b, &obj->b);
        int32_t r = (int32_t)stage_math_rand(sp);
        if (!s)
            continue;
        s->b.y += (int16_t)r * 32;
        s->b.course_pos += (r >> 16) * 32;
        vz_set_byte(&s->b, 1, r >> 8);
        vz_set_byte(&s->b, 2, r >> 16);
    }
}

void hover_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct obj_body *b = &obj->b;
    b->work0[HOVER_MARE] = enemy_take_mare(obj);
    b->gouraud = 0x1B04;
    w0_set32(obj, HOVER_LEVEL, b->y);
    b->vy = 7 << 16 | HOVER_SMALL;
    vz_set_byte(b, FACES_RIGHT, 0);
    enemy_begin(user, obj);
}

/* The way it wants to go, seen from the way it faces: must it turn round? */
static int hover_turns(const struct obj_body *b, int right)
{
    return (vz_byte(b, FACES_RIGHT) != 0) != (right != 0);
}

static void hover_idle(struct stage_play *sp, struct obj_node *obj, const struct alife *a)
{
    struct obj_body *b = &obj->b;
    b->rot_z = 0;
    if (enemy_has_prey(a))
        hover_state(obj, HOVER_EAT, 120);
    /* It keeps some 320 units from the ground, or else the ceiling: each at its own height,
     * made of where its record is. */
    int32_t top, floor, level = w0_s32(obj, HOVER_LEVEL);
    ground_height(&sp->ground, b->x, b->z, b->y, &top, &floor);
    uint32_t record = a ? ALIFE_ADDR + ALIFE_SIZE * (uint32_t)(a - sp->alife.records) : 0xFFFFFFFFu;
    int32_t clear = UNITS(320) + (int16_t)(record << 8 | (record >> 8 & 0xFFu)) * 256;
    if (level > floor - clear)
        w0_set32(obj, HOVER_LEVEL, level - 0x8000);
    else if (level < top + clear)
        w0_set32(obj, HOVER_LEVEL, level + 0x8000);
    if (hover_count_down(b) < 0) {
        b->vy = set_half(b->vy, 0, 0);
        if (enemy_hungry(a) && !((vz_byte(b, SPORE_COUNT) + a->life) & 31) && enemy_sees_prey(a))
            hover_state(obj, HOVER_HUNT, 120);
        if (!sp->pl_obj->b.work0[6] && !hover_turns(b, enemy_player_dist(sp, obj) > 0) &&
            stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(120)) >= 0)
            hover_state(obj, SWELLING, 8);
    }
    hover_shrink(b, 0x71);
}

static void hover_hunt(struct obj_node *obj, const struct alife *a)
{
    struct obj_body *b = &obj->b;
    if (hover_count_down(b) < 0) {
        hover_state(obj, HOVERING, 60);
        return;
    }
    if (enemy_has_prey(a)) {
        hover_state(obj, HOVER_EAT, 120);
        return;
    }
    if (!enemy_sees_prey(a)) {
        hover_state(obj, HOVERING, 60);
        return;
    }
    int ahead = a->contact & ALIFE_SEEN_AHEAD;
    w0_set32(obj, HOVER_LEVEL, w0_s32(obj, HOVER_LEVEL) + (a->seen->y > b->y ? 0x10000 : -0x10000));
    b->course_pos += ahead ? 0x10000 : -0x10000;
    if (hover_ticks(b) > 108 && !(vz_byte(b, SPORE_COUNT) & 8) && hover_turns(b, ahead))
        hover_state(obj, HOVER_TURN, 60);
}

/* How far the player is into its edge, 0 at 50 units: d units from the middle. */
static int32_t hover_push(int32_t d) { return (d > 0 ? UNITS(50) - d : -(UNITS(50) + d)) >> 4; }
/* How much it takes them along, by the byte: up to 80 units. */
static int hover_take(int32_t d)
{
    int32_t t = (d > 0 ? UNITS(56) - d : -(UNITS(56) + d)) >> 16;
    int8_t near = (int8_t)t;
    return near > 80 ? 80 : near < -80 ? -80 : t;
}

/* 0 if that was the end of it. */
static int hover_swollen(struct obj_sys *sys, struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    if (hover_count_down(b) < 0) {
        b->vy = set_half(b->vy, 0, 0);
        if (stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(180)) < 0)
            hover_state(obj, HOVERING, 60);
    }
    if (sp->pl.dash_timer && stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(56)) >= 0) {
        b->vx = pl->vx * 2;
        b->vy = pl->vy * 2;
        if (b->vy >= -0x10000 && b->vy <= 0x10000)
            b->vy = -0x10000;
        b->vz = 0;
        enemy_knock(sys, sp, obj);
        return 0;
    }
    if (stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(39)) >= 0 && !pl->work0[6] &&
        (int8_t)sp->pl.hit_cooldown <= 0) {
        vz_set_byte(b, TAKE_X, hover_take(min32(enemy_player_dist(sp, obj), UNITS(100))));
        vz_set_byte(b, TAKE_Y, hover_take(pl->y - b->y));
        hover_shed(sp, obj, 1);
        hover_state(obj, SHRINKING, 180);
        sfx_play(3, 3, 5);                  /* 0x060BA400 */
        return 1;
    }
    if (stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(50)) >= 0) {
        if (!(vz_byte(b, SPORE_COUNT) & 31))
            hover_shake_off(sp, obj, 1);
        sp->push_vx = hover_push(min32(enemy_player_dist(sp, obj), UNITS(56)));
        sp->push_vy = hover_push(pl->y - b->y);
    }
    return 1;
}

static void hover_shrinking(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    if (hover_count_down(b) < 0)
        hover_state(obj, HOVERING, 60);
    if (!(hover_ticks(b) & 31))
        hover_shake_off(sp, obj, hover_ticks(b) >> 7 & 3);
    if (stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(120)) < 0 && !pl->work0[6]) {
        /* after them */
        int32_t level = w0_s32(obj, HOVER_LEVEL);
        w0_set32(obj, HOVER_LEVEL, level + (int16_t)((pl->y - level) >> 16) * 1024);
        int32_t d = (int16_t)(min32(enemy_player_dist(sp, obj), UNITS(400)) >> 16) * 1024;
        b->course_pos += d;
        if (hover_turns(b, d > 0))
            hover_state(obj, HOVER_TURN, 60);
    }
    hover_shrink(b, 0x71);
    b->rot_z = (int16_t)(b->rot_z - (b->rot_z >> 4));
    if (hover_ticks(b) > 144) {
        int x = vz_byte(b, TAKE_X), y = vz_byte(b, TAKE_Y);
        x -= x >> 3;
        y -= y >> 3;
        vz_set_byte(b, TAKE_X, x);
        vz_set_byte(b, TAKE_Y, y);
        sp->push_vx = x * 0x4000;
        sp->push_vy = y * 0x4000;
    }
}

static void hover_draw(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    if (!sp->gs.draw_pass)
        return;
    int32_t sn, cs, level = w0_s32(obj, HOVER_LEVEL);
    w0_set16(obj, HOVER_BOB, (int16_t)(w0_s16(obj, HOVER_BOB) + 0x100));
    math_sincos(w0_s16(obj, HOVER_BOB), &sn, &cs);
    b->y = level + sn * 32;
    int size = (uint16_t)hover_size(b) >> 8;
    if (b->work0[HOVER_STATE] == 4 * SWOLLEN) {
        math_sincos((int16_t)(((int8_t)b->anim_index - 3) * 0x1111), &sn, &cs);
        size += (int8_t)(-cs >> 8) >> 4;
    }
    uint8_t picture[24];
    hover_picture(sp, b, size, 4, picture);
    path_place_obj(&sp->path, obj);
    alife_follow(sp, obj);
    enemy_keep_clear(sp, obj, &level, UNITS(40));
    w0_set32(obj, HOVER_LEVEL, level);
    if (!stage_drawing(sp))
        return;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    stage_draw_picture_unscaled(sp, b, picture);
    mtx_pop(&sp->ms);
}

/* 0x060B9CD0 */
void hover_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (enemy_not_now(sp, obj, b->work0[HOVER_MARE]))
        return;
    if (enemy_left_behind(sp, obj)) {
        enemy_free(sp, obj);
        return;
    }
    enum hover_state state = b->work0[HOVER_STATE] / 4;
    if (state != SHRINKING && enemy_far(sp, obj))
        return;
    if (!sp->gs.freeze) {
        const struct enemy_type *type = enemy_type_of(sp, obj);
        spr_anim_step(sp, obj, enemy_script(sp, type, state));
        vz_set_byte(b, SPORE_COUNT, vz_byte(b, SPORE_COUNT) - 1);
        if (!(vz_byte(b, SPORE_COUNT) & 127))
            hover_shed(sp, obj, 1);
        if (enemy_loop(sp, obj)) {
            spr_anim_step(sp, obj, enemy_script(sp, type, HOVER_HELD));
            stage_draw_billboard(sp, b);
            return;
        }
        if (b->draw_flags & HELD) {
            if (state != HOVER_HELD)
                hover_state(obj, HOVER_HELD, 180);
            hover_shrink(b, 0xE2);
        }
        state = b->work0[HOVER_STATE] / 4;
        if (state != SWOLLEN) {
            if (b->draw_flags & DASHED) {
                enemy_knock(sys, sp, obj);
                return;
            }
            touch_add(&sp->touch, obj, state == SHRINKING ? 24 : 48, 0x100);
        }
        struct alife *a = alife_of(sp, obj);
        switch (state) {
        case HOVERING:
            hover_idle(sp, obj, a);
            break;
        case HOVER_HUNT:
            hover_hunt(obj, a);
            break;
        case HOVER_EAT: {
            vz_set_byte(b, FACES_RIGHT, a->contact & ALIFE_TOUCHED_AHEAD ? 1 : 0);
            int ate = enemy_eat(obj, a, hover_count_down(b));
            if (ate != EATING)
                hover_state(obj, ate == FULL ? HOVER_FED : HOVERING, ate == FULL ? 120 : 60);
            break;
        }
        case SWELLING:
            if (hover_count_down(b) < 0) {
                hover_shed(sp, obj, 2);
                hover_state(obj, SWOLLEN, 180);
            }
            hover_set_size(b, min32(hover_size(b) + 0x280, HOVER_BIG));
            if (!(vz_byte(b, SPORE_COUNT) & 3))
                hover_shed(sp, obj, 1);
            break;
        case SWOLLEN:
            if (!hover_swollen(sys, sp, obj))
                return;
            break;
        case SHRINKING:
            hover_shrinking(sp, obj);
            break;
        case HOVER_HELD:
        case HOVER_FED:
            if (hover_count_down(b) < 0)
                hover_state(obj, HOVERING, 60);
            break;
        case HOVER_TURN:
            if (hover_count_down(b) < 0) {
                b->draw_flags ^= FLIPPED;
                vz_set_byte(b, FACES_RIGHT, vz_byte(b, FACES_RIGHT) ^ 1);
                hover_state(obj, HOVERING, 60);
            }
            break;
        }
    }
    hover_draw(sp, obj);
}

/* ---- Frozen Bell: the snowman (PRG2P 0x060BD020) ----
 * It hops back and forth until NiGHTS comes level with it, and throws flakes then. One that
 * hits shuts the player in snow, until it falls on the ground or is shaken off. */

#define HOP_STATE    4      /* obj+4: enum hop_state */
#define HOP_MARE     5
#define HOP_LANDS    6      /* landings since it last turned round */
#define HOP_TIMER    8
#define HOP_THROWN   9
#define HOP_ONFLOOR  10
#define HOP_AIRBORNE 11
#define HOP_DELAY    12     /* ticks left before the next hop */
enum hop_state { HOPPING, HOP_SEEN, HOP_THROW, FLAKE_FLIES, HOP_CAUGHT = -34, HOP_KNOCKED = -1, HOP_HELD = -2 };
#define HOP_VY UNITS(-18)

static void hopper_state(struct obj_node *obj, int state)
{
    obj->b.work0[HOP_STATE] = (uint8_t)state;
    obj->b.anim_index = obj->b.anim_timer = 0;
    w0_set16(obj, HOP_LANDS, 0);
}

/* 0x060BD6AE */
static int hopper_clamp(const struct stage_play *sp, struct obj_node *obj)
{
    int32_t top, ground;
    ground_height(&sp->ground, obj->b.x, obj->b.z, obj->b.y, &top, &ground);
    if (top > obj->b.y) {
        obj->b.y = top;
        return 1;
    }
    if (ground - UNITS(18) >= obj->b.y)
        return 0;
    obj->b.y = ground - UNITS(18);
    return 1;
}

/* Landed: maybe it turns to face the player at the next hop. */
static void hopper_land(struct stage_play *sp, struct obj_node *obj, int32_t rest)
{
    struct obj_body *b = &obj->b;
    b->work0[HOP_AIRBORNE] = 0;
    b->vy = HOP_VY;
    b->y = rest;
    b->anim_index = 7;
    b->work0[HOP_DELAY] = 14;
    int32_t d = enemy_player_dist(sp, obj);
    if (sp->pl_obj->b.vx > 0 ? d <= 0 && d >= -UNITS(600) && b->vx <= 0 : d > 0 && d < UNITS(600) && b->vx > 0)
        w0_set16(obj, HOP_LANDS, 1);
    w0_set16(obj, HOP_LANDS, (int16_t)(w0_s16(obj, HOP_LANDS) + 1));
}

/* 0x060BD4CC: it lands every 48 ticks, and turns round at every second landing. */
static void hopper_hop(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    if (hopper_clamp(sp, obj)) {
        b->work0[HOP_ONFLOOR] = 2;
        return;
    }
    b->work0[HOP_DELAY]--;
    if ((int8_t)b->work0[HOP_DELAY] < 0) {
        b->work0[HOP_DELAY] = 0xFF;
        b->work0[HOP_AIRBORNE] = 1;
        b->course_pos += b->vx;
        int32_t top, ground;
        ground_height(&sp->ground, b->x, b->z, b->y, &top, &ground);
        b->vy += 0x6000;
        b->anim_index = b->vy >= 0 ? 5 : 6;
        b->y += b->vy;
        if (ground - UNITS(18) < b->y)
            hopper_land(sp, obj, ground - UNITS(18));
    }
    if (b->work0[HOP_MARE] == sp->mare && w0_s16(obj, HOP_LANDS) == 2) {
        w0_set16(obj, HOP_LANDS, 0);
        b->vx = -b->vx;
        b->draw_flags ^= FLIPPED;
    }
}

/* 0x060BD654: the player comes towards it, within ahead units and dy of its height. */
static int hopper_sees_player(const struct stage_play *sp, const struct obj_node *obj, int32_t ahead, int32_t dy)
{
    const struct obj_body *pl = &sp->pl_obj->b;
    int32_t d = enemy_player_dist(sp, obj);
    if (pl->vx > 0 ? d > 0 || -ahead > d : d <= 0 || ahead <= d)
        return 0;
    return obj->b.y > pl->y ? pl->y >= obj->b.y - dy : obj->b.y + dy > pl->y;
}

/* 0x060BD60E */
static void hopper_face_player(struct stage_play *sp, struct obj_node *obj)
{
    int right = enemy_player_dist(sp, obj) <= 0;
    if ((obj->b.vx > 0) == right)
        obj->b.draw_flags ^= FLIPPED;
    obj->b.vx = right ? 0x36000 : -0x36000;
}

/* 0x060BDB94 on: a piece of the snow a player was shut in. */
static void snow_piece_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (!--b->work0[8]) {
        obj_free(sys, obj);
        return;
    }
    sp->pl_obj->b.vx = sp->pl_obj->b.vy = 0;
    b->course_pos += b->vx;
    b->vy += 0x800;
    b->y += b->vy;
    if (!sp->gs.draw_pass)
        return;
    path_place_obj(&sp->path, obj);
    enemy_draw_unscaled(sp, b);
}

#define SNOW_PIECES 0x060BDBE4      /* four sprites */

static void snow_piece_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    path_place_obj(&sp->path, obj);
    b->rot_x = 0x100;
    b->work0[8] = 20;
    b->course_pos = sp->pl_obj->b.course_pos;
    b->y = sp->pl_obj->b.y;
    const uint8_t *gfx = stage_mem(sp, SNOW_PIECES + 4 * (stage_random(sp) & 3), 4);
    b->gfx = gfx ? be32(gfx) : 0;
    b->frame = 0;
    obj->handler = snow_piece_handler;
    obj->handler_id = 0x060BDC38;
    snow_piece_handler(sys, obj, sp);
}

static void snow_breaks(struct stage_play *sp, int by_player)
{
    for (int i = 16; i; i--) {
        if (by_player)
            stage_random(sp);
        struct obj_node *piece = stage_spawn(sp, OBJ_LIST_EFFECT, snow_piece_init, 0x060BDBF4);
        const uint8_t *way = stage_mem(sp, 0x060BDB0C + 8u * (unsigned)i, 8);
        if (!piece || !way)
            continue;
        piece->b.course_pos = sp->pl_obj->b.course_pos;
        piece->b.y = sp->pl_obj->b.y;
        piece->b.course = sp->pl_obj->b.course;
        piece->b.vx = (int32_t)be32(way);
        piece->b.vy = (int32_t)be32(way + 4);
    }
    sp->pl.flags &= (uint8_t)~PLAYER_INPUT_LOCK;
    sp->pl_obj->b.vx = 0;
    if (by_player)
        sp->pl_obj->b.vz = 0;
    sp->hopper_calm = 0;
}

static void player_safe_for(struct stage_play *sp, unsigned ticks)
{
    struct obj_body *pl = &sp->pl_obj->b;
    pl->work64 = (int32_t)(((uint32_t)pl->work64 & 0x00FFFFFFu) | ticks << 24);
}

/* 0x060BD974: the player shut in snow. obj+13 counts the buttons they press. */
static void snow_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    b->vy += 0x6000;
    player_safe_for(sp, 60);
    int32_t top, ground;
    ground_height(&sp->ground, pl->x, pl->z, pl->y, &top, &ground);
    pl->rot_z = b->rot_z;
    w0_set16(sp->pl_obj, 4, b->rot_z);
    if (ground - UNITS(60) < b->y) {
        snow_breaks(sp, 0);
        obj_free(sys, obj);
        return;
    }
    b->y += b->vy;
    pl->y = b->y;
    pl->course_pos = b->course_pos;
    b->course = pl->course;
    sp->pl.flags |= PLAYER_INPUT_LOCK;
    if (sp->gs.pad1.trig & 0x70u && (int8_t)++b->work0[13] > 1) {
        snow_breaks(sp, 1);
        obj_free(sys, obj);
        return;
    }
    if (!sp->gs.draw_pass)
        return;
    path_place_obj(&sp->path, obj);
    if (!stage_drawing(sp))
        return;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_rot_z(&sp->ms, b->rot_z);
    mtx_scale(&sp->ms, UNITS(10), 0x18000, UNITS(10));
    stage_draw_model_points(sp, 0x060A0C60, b->gouraud, NULL);
    mtx_pop(&sp->ms);
}

/* 0x060BD924 */
static void snow_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    sp->hopper_calm = 1;
    b->course_pos = pl->course_pos;
    b->y = pl->y;
    b->course = pl->course;
    b->rot_z = pl->rot_z;
    b->vy = 0x18000;
    b->gouraud = 0x1D7E;
    b->work0[13] = 0;
    pl->vx = pl->vy = 0;
    obj->handler = snow_handler;
    obj->handler_id = 0x060BD974;
}

#define SNOW_SCRIPTS 0x060BD2B0

/* 0x060BD766, 0x060BD794, 0x060BD818 */
static void flake_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    if (obj->handler_id == 0x060BD766) {
        path_place_obj(&sp->path, obj);
        b->work0[8] = 150;
        b->rot_x = 0x200;
        b->gfx = 0x060BA704;
        b->gouraud = 0x1B04;
        b->work0[HOP_STATE] = FLAKE_FLIES;
        b->anim_index = b->anim_timer = 0;
        obj->handler_id = 0x060BD794;
    }
    if (!sp->gs.freeze) {
        spr_anim_step(sp, obj, 0x060BBC2C);
        if (!--b->work0[8] || b->work0[HOP_STATE] != FLAKE_FLIES) {
            sfx_stop(3);                    /* 0x060BD8BE, 0x060BD8E6 */
            obj_free(sys, obj);
            return;
        }
        b->course_pos += b->vx;
        if (!sp->pl.dash_timer && sp->hopper_calm != 1 && !((uint32_t)pl->work64 >> 24) &&
            stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(15)) >= 0) {
            player_safe_for(sp, 60);
            b->vx = 0;
            pl->vx = pl->vz = 0;
            sp->pl.flags |= PLAYER_INPUT_LOCK;
            sp->pl.held = 0;
            stage_spawn(sp, OBJ_LIST_EFFECT, snow_init, 0x060BD924);
            b->work0[HOP_STATE] = FLAKE_FLIES + 1;
        }
    }
    if (!sp->gs.draw_pass)
        return;
    path_place_obj(&sp->path, obj);
    enemy_draw_unscaled(sp, b);
}

/* 0x060BD6DA */
static void hopper_throw_flake(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    int16_t odd = (int16_t)((stage_random(sp) & 15) + 1);
    struct obj_node *flake = stage_spawn(sp, OBJ_LIST_EFFECT, flake_handler, 0x060BD766);
    int32_t along = (int32_t)(stage_random(sp) & 0x50000) - 0x28000;
    int32_t up = (int32_t)(stage_random(sp) & 0x50000) - 0x28000;
    stage_random(sp);
    b->vz = 1;      /* the flakes are on their way */
    if (!flake)
        return;
    w0_set16(flake, 2, odd);
    flake->b.course_pos = b->course_pos + along;
    flake->b.y = b->y + up;
    flake->b.course = b->course;
    flake->b.vx = -b->vx;
}

void hopper_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    sp->hopper_calm = 0;
    b->work0[HOP_STATE] = HOPPING;
    b->work0[HOP_MARE] = (uint8_t)((uint16_t)b->rot_z >> 12);
    b->vy = HOP_VY;
    b->vx = -0x24000;
    b->vz = 0;
    b->work0[HOP_DELAY] = 4;
    enemy_begin(sp, obj);
}

/* 0x060BD414 */
static void hopper_throw(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    if (!((uint32_t)sp->pl_obj->b.work64 >> 24)) {
        b->course_pos += b->vx;
        hopper_clamp(sp, obj);
        if (!b->vz) {
            sfx_play(3, 3, 14);             /* 0x060BD444 */
            for (int i = 0; i < 5; i++)
                hopper_throw_flake(sp, obj);
        }
        if (--b->work0[HOP_TIMER])
            return;
        b->vz = 0;
        b->work0[HOP_THROWN] = 0;
    }
    b->vx = b->vx > 0 ? -0x24000 : 0x24000;
    hopper_state(obj, HOPPING);
}

static void hopper_act(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    int safe = ((uint32_t)sp->pl_obj->b.work64 >> 24) != 0;
    switch ((int8_t)b->work0[HOP_STATE]) {
    case HOPPING:
        hopper_hop(sp, obj);
        if (hopper_sees_player(sp, obj, UNITS(300), UNITS(9)) && !safe && sp->hopper_calm != 1)
            hopper_state(obj, HOP_SEEN);
        break;
    case HOP_SEEN:
        if (safe || sp->hopper_calm == 1 || sp->pl.mode == PLAYER_MODE_HOLD || sp->pl.mode == 20) {
            hopper_state(obj, HOPPING);
            break;
        }
        b->work0[HOP_THROWN] = 1;
        b->work0[HOP_TIMER] = 90;
        hopper_state(obj, HOP_THROW);
        hopper_face_player(sp, obj);
        break;
    case HOP_THROW:
        hopper_throw(sp, obj);
        break;
    }
}

/* 0x060BD0A0 */
void hopper_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (enemy_not_now(sp, obj, b->work0[HOP_MARE]))
        return;
    if (enemy_left_behind(sp, obj)) {
        enemy_free(sp, obj);
        return;
    }
    if (enemy_far(sp, obj))
        return;
    if (!sp->gs.freeze) {
        if (sp->hopper_calm != 1) {
            int caught = (int8_t)b->work0[HOP_STATE] == HOP_CAUGHT;
            if (caught ? !enemy_spiral(sp, obj) : enemy_loop(sp, obj)) {
                if (caught)
                    return;
                sp->pl.flags &= (uint8_t)~PLAYER_INPUT_LOCK;
                b->work0[HOP_STATE] = (uint8_t)HOP_CAUGHT;
                b->anim_index = b->anim_timer = 0;
                caught = 1;
            }
            if (caught) {
                spr_anim_step(sp, obj, 0x060BA67A);
                stage_draw_billboard(sp, b);
                return;
            }
            if (b->draw_flags & DASHED) {
                b->work0[HOP_STATE] = (uint8_t)HOP_KNOCKED;
                enemy_knock(sys, sp, obj);
                return;
            }
        }
        if (sp->hopper_calm != 1 && b->draw_flags & HELD) {
            b->work0[HOP_STATE] = (uint8_t)HOP_HELD;
        } else {
            if ((int8_t)b->work0[HOP_STATE] < 0)
                hopper_state(obj, HOPPING);
            const uint8_t *script = stage_mem(sp, SNOW_SCRIPTS + 4u * b->work0[HOP_STATE], 4);
            if (script)
                spr_anim_step(sp, obj, be32(script));
            hopper_act(sp, obj);
        }
        touch_add(&sp->touch, obj, 40, 0x100);
    }
    if (!sp->gs.draw_pass)
        return;
    path_place_obj(&sp->path, obj);
    alife_follow(sp, obj);
    stage_draw_billboard(sp, b);
}

/* ---- Mystic Forest (PRG3P 0x060BC664) ----
 * Eight lights go round it. When the player is near they gather over its head into one,
 * which it throws; then it has eight new ones. */

#define CIRCLED_STATE  4    /* obj+4: enum circled_state */
#define CIRCLED_LIGHTS 5    /* obj+5: a bit for each light it has */
#define CIRCLED_CALL   6    /* obj+6: 1 they gather, 2 they are one */
#define CIRCLED_MARE   7
#define CIRCLED_SCRIPT 8
#define CIRCLED_WAIT   10   /* ticks since it last threw */
#define CIRCLED_REST   12
/* work64: how far it is from its place along the course */
enum circled_state {
    WALKING, WALK_TURN, CALLING, AIMING, AIM_TURN, THROWN, CIRCLED_EAT, CIRCLED_HUNT, HUNT_TURN,
    CIRCLED_GONE = -34, CIRCLED_KNOCKED = -1, CIRCLED_HELD = -2,
};

static void circled_script(struct obj_node *obj, unsigned script)
{
    if (obj->b.work0[CIRCLED_SCRIPT] == script)
        return;
    obj->b.work0[CIRCLED_SCRIPT] = (uint8_t)script;
    obj->b.anim_index = obj->b.anim_timer = 0;
}

static void light_init(struct obj_sys *sys, struct obj_node *obj, void *user);
static void bolt_init(struct obj_sys *sys, struct obj_node *obj, void *user);

/* 0x060BCB0A */
static void circled_light_up(struct stage_play *sp, struct obj_node *obj)
{
    for (int i = 0; i < 8; i++) {
        struct obj_node *light = stage_spawn(sp, OBJ_LIST_STAGE, light_init, 0x060BCCE2);
        if (!light)
            continue;
        w0_set32(light, 0, enemy_ref(sp, obj));
        light->b.rot_y = light->b.rot_x = (int16_t)(uint16_t)(i * 0x2000);
        light->b.work0[CIRCLED_LIGHTS] = (uint8_t)(1u << i);
    }
    obj->b.work0[CIRCLED_LIGHTS] = 0xFF;
}

void circled_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct obj_body *b = &obj->b;
    b->work0[CIRCLED_MARE] = enemy_take_mare(obj);
    b->gouraud = 0x1B04;
    circled_light_up(user, obj);
    enemy_begin(user, obj);
}

/* 0x060BC6B8: the tick after its window has gone, so that the lights have seen it. */
static void circled_gone_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)user;
    obj_free(sys, obj);
}

static int circled_moves(struct obj_body *b, int32_t vx)
{
    b->course_pos += vx;
    b->work64 += vx;
    return vx > 0 ? b->work64 >= UNITS(213) : b->work64 <= -UNITS(213);
}

/* 0x060BCBCC: 1 once it has turned round. */
static int circled_turned(struct obj_body *b)
{
    if (b->anim_index != 5)
        return 0;
    b->draw_flags ^= FLIPPED;
    return 1;
}

/* 0x060BCC44: runs, ever faster, at the height of the one it sees. */
static void circled_run(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    const struct alife *a = alife_of(sp, obj);
    int32_t vx = b->vx + (b->draw_flags & FLIPPED ? 0x4000 : -0x4000);
    b->vx = vx > UNITS(8) ? UNITS(8) : vx < -UNITS(8) ? -UNITS(8) : vx;
    b->course_pos += b->vx;
    b->work64 += b->vx;
    /* having seen nobody yet, the game reads a height from address 52, near enough 0 */
    int32_t dy = (a && a->seen ? a->seen->y : 0) - b->y;
    b->y += dy > 0 ? 0x18000 : dy < 0 ? -0x18000 : 0;
}

/* 0x060BCBE4: is the player behind it? */
static int circled_must_turn(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    int32_t d = enemy_player_dist(sp, obj);
    if ((d < 0) == !(b->draw_flags & FLIPPED)) {
        if (d > UNITS(141) || d < -UNITS(141))
            circled_run(sp, obj);
        else
            b->vx = 0;
        return 0;
    }
    b->vx = 0;
    return 1;
}

static void circled_act(struct stage_play *sp, struct obj_node *obj, const struct alife *a)
{
    struct obj_body *b = &obj->b;
    uint8_t *state = &b->work0[CIRCLED_STATE];
    switch (*state) {
    case WALKING:
        circled_script(obj, 0);
        if (!b->work0[CIRCLED_LIGHTS])
            circled_light_up(sp, obj);
        if (sp->mare != b->work0[CIRCLED_MARE])
            break;
        if (circled_moves(b, b->draw_flags & FLIPPED ? 0x18000 : -0x18000)) {
            *state = WALK_TURN;
            break;
        }
        w0_set16(obj, CIRCLED_WAIT, (int16_t)(w0_s16(obj, CIRCLED_WAIT) + 1));
        int32_t d = (uint16_t)w0_s16(obj, CIRCLED_WAIT) >= 38 ? enemy_player_dist(sp, obj) : UNITS(142);
        if (d <= UNITS(141) && d >= -UNITS(141)) {
            b->work0[CIRCLED_CALL] = 1;
            *state = CALLING;
        } else if (enemy_sees_prey(a)) {
            *state = CIRCLED_HUNT;
        }
        break;
    case WALK_TURN:
        circled_script(obj, 5);
        if (circled_turned(b))
            *state = WALKING;
        break;
    case CALLING: {
        circled_script(obj, 0);
        struct obj_node *bolt = stage_spawn(sp, OBJ_LIST_STAGE, bolt_init, 0x060BCF38);
        if (bolt)
            w0_set32(bolt, 0, enemy_ref(sp, obj));
        *state = AIMING;
    }   /* fall through */
    case AIMING:
        circled_script(obj, 4);
        if (!b->work0[CIRCLED_CALL]) {
            w0_set16(obj, CIRCLED_REST, 0);
            *state = THROWN;
        } else if (circled_must_turn(sp, obj)) {
            *state = AIM_TURN;
        }
        break;
    case AIM_TURN:
        circled_script(obj, 5);
        if (!b->work0[CIRCLED_CALL]) {
            w0_set16(obj, CIRCLED_REST, 0);
            b->draw_flags ^= FLIPPED;
            *state = THROWN;
        } else if (circled_turned(b)) {
            *state = AIMING;
        }
        break;
    case THROWN:
    case CIRCLED_EAT:
        circled_script(obj, *state == THROWN ? 6 : 1);
        w0_set16(obj, CIRCLED_REST, (int16_t)(w0_s16(obj, CIRCLED_REST) + 1));
        if (w0_s16(obj, CIRCLED_REST) >= 60) {
            w0_set16(obj, CIRCLED_REST, 0);
            *state = WALKING;
        }
        break;
    case CIRCLED_HUNT:
        circled_script(obj, 4);
        if (!enemy_sees_prey(a)) {
            *state = WALKING;
        } else if (b->draw_flags & FLIPPED) {
            /* 0x060BCC24 takes the wrong bit for where the other one is: it only ever
             * hunts to the left */
            b->vx = 0;
            *state = HUNT_TURN;
        } else {
            circled_run(sp, obj);
        }
        break;
    case HUNT_TURN:
        circled_script(obj, 5);
        if (circled_turned(b))
            *state = CIRCLED_HUNT;
        break;
    }
}

/* 0x060BCCB2 */
static void circled_keep_clear(const struct stage_play *sp, struct obj_body *b)
{
    int32_t top, floor;
    ground_height(&sp->ground, b->x, b->z, b->y, &top, &floor);
    if (b->y > floor - UNITS(40))
        b->y = floor - UNITS(40);
    else if (b->y != floor - UNITS(40) && b->y <= top + UNITS(40))
        b->y = top + UNITS(40);
}

/* 0x060BC6C8 */
void circled_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (enemy_left_behind(sp, obj)) {
        alife_drop_enemy(sp, obj);
        b->work0[CIRCLED_STATE] = (uint8_t)CIRCLED_GONE;
        obj->handler = circled_gone_handler;
        obj->handler_id = 0x060BC6B8;
        return;
    }
    if (enemy_far(sp, obj))
        return;
    if (!sp->gs.freeze) {
        struct alife *a = alife_of(sp, obj);
        int8_t state = (int8_t)b->work0[CIRCLED_STATE];
        if (state == CIRCLED_GONE) {
            if (!enemy_spiral(sp, obj))
                return;
        } else if (enemy_loop(sp, obj)) {
            b->work0[CIRCLED_STATE] = (uint8_t)CIRCLED_GONE;
            circled_script(obj, 2);
        } else if (b->draw_flags & DASHED) {
            b->work0[CIRCLED_STATE] = (uint8_t)CIRCLED_KNOCKED;
            enemy_knock(sys, sp, obj);
            return;
        } else {
            if (b->draw_flags & HELD) {
                b->work0[CIRCLED_STATE] = (uint8_t)CIRCLED_HELD;
                circled_script(obj, 2);
            } else {
                b->rot_z = 0;
                if (state < 0)
                    b->work0[CIRCLED_STATE] = WALKING;
                if (b->work0[CIRCLED_STATE] != CALLING && a && a->contact & ALIFE_TOUCHES && a->contact & ALIFE_SEES_PIAN) {
                    w0_set16(obj, CIRCLED_REST, 0);
                    b->work0[CIRCLED_STATE] = CIRCLED_EAT;
                }
                circled_act(sp, obj, a);
            }
            if (sp->mare == b->work0[CIRCLED_MARE])
                touch_add(&sp->touch, obj, 40, 0x100);
            path_place_obj(&sp->path, obj);
            circled_keep_clear(sp, b);
        }
        spr_anim_step(sp, obj, enemy_script(sp, enemy_type_for(4, 0x060BC664), b->work0[CIRCLED_SCRIPT]));
        alife_follow(sp, obj);
    }
    if (sp->gs.draw_pass)
        stage_draw_billboard(sp, b);
}

/* -- its lights --
 * The first word holds whose they are; course_pos how far out they are, in units. */

#define LIGHT_GFX 0x060BB5EA

static void light_draw(struct stage_play *sp, struct obj_node *obj, unsigned shades)
{
    if (!sp->gs.draw_pass)
        return;
    obj->b.gouraud = (uint16_t)(shades + (++obj->b.anim_timer & 7u));
    stage_draw_billboard(sp, &obj->b);
}

static int light_lost(struct obj_sys *sys, struct stage_play *sp, struct obj_node *obj)
{
    if (stage_obj_near_player(sp, obj->b.x, obj->b.y, obj->b.z, UNITS(512)) >= 0)
        return 0;
    obj_free(sys, obj);
    return 1;
}

/* 0x060BCED8: flies off, its owner gone. */
static void light_flies_off(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (light_lost(sys, sp, obj))
        return;
    int32_t sn, cs;
    math_sincos(obj->b.rot_y, &sn, &cs);
    obj->b.x += cs * 16;
    obj->b.z += sn * 16;
    light_draw(sp, obj, 0x1EDA);
}

/* 0x060BCE7C: at most 3 units nearer to a point. 1 if it is within that. */
static int light_moves(struct obj_body *b, int32_t x, int32_t y, int32_t z)
{
    int32_t way[3];
    int dist = (int)unit_vector(x - b->x, y - b->y, z - b->z, way);
    int step = dist < 3 ? dist : 3;
    b->x += way[0] * step;
    b->y += way[1] * step;
    b->z += way[2] * step;
    return dist <= 3;
}

/* 0x060BCD14, 0x060BCD50 */
static void light_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    struct obj_node *owner = enemy_deref(sp, w0_s32(obj, 0));
    int free = sp->gs.freeze || (int8_t)b->work0[CIRCLED_STATE] < 0;
    if (!free) {
        b->work0[CIRCLED_STATE] = owner->b.work0[CIRCLED_STATE];
        free = (int8_t)b->work0[CIRCLED_STATE] < 0;
    }
    if (free) {                             /* 0x060BCF20 */
        owner->b.work0[CIRCLED_LIGHTS] &= (uint8_t)~b->work0[CIRCLED_LIGHTS];
        obj->handler = light_flies_off;
        obj->handler_id = 0x060BCED8;
        light_flies_off(sys, obj, sp);
        return;
    }
    int out = obj->handler_id == 0x060BCD50;        /* they have all been out there */
    if (!out && b->course_pos >= 36)
        obj->handler_id = 0x060BCD50;
    int32_t sn, cs;
    b->rot_y = (int16_t)(b->rot_y + 0x200);
    math_sincos(b->rot_y, &sn, &cs);
    const struct obj_body *o = &owner->b;
    if (out && o->work0[CIRCLED_CALL] == 1) {
        b->course_pos = b->course_pos > 0 ? b->course_pos - 1 : 0;
        int32_t r = b->course_pos * 4;
        if (light_moves(b, o->x + cs * r, o->y - UNITS(64), o->z + sn * r)) {
            owner->b.work0[CIRCLED_LIGHTS] &= (uint8_t)~b->work0[CIRCLED_LIGHTS];
            if (!owner->b.work0[CIRCLED_LIGHTS])
                owner->b.work0[CIRCLED_CALL] = 2;
            obj_free(sys, obj);
            return;
        }
    } else {
        b->course_pos = b->course_pos < 36 ? b->course_pos + 1 : 36;
        int32_t r = b->course_pos * 4;
        light_moves(b, o->x + cs * r, o->y - UNITS(32) + sn * 64, o->z + sn * r);
    }
    light_draw(sp, obj, 0x1EDA);
}

/* 0x060BCCE2 */
static void light_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    const struct obj_node *owner = enemy_deref(user, w0_s32(obj, 0));
    struct obj_body *b = &obj->b;
    b->gfx = LIGHT_GFX;
    b->frame = 1;
    b->rot_x = 0x100;
    b->x = owner->b.x;
    b->y = owner->b.y;
    b->z = owner->b.z;
    b->gouraud = 0x1EDA;
    obj->handler = light_handler;
    obj->handler_id = 0x060BCD14;
}

/* 0x060BD080: thrown. */
static void bolt_flies(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    if (light_lost(sys, sp, obj))
        return;
    int motion = sp->pl.anim.motion_req;
    if (stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(32)) >= 0 && motion != 0x48 && motion != 0x49) {
        if (!pl->work0[6] && !player_is_hurt(sp) && !((uint32_t)pl->work64 >> 24)) {
            player_safe_for(sp, 120);
            sp->pl.trick = 6;
            if ((int8_t)sp->pl.hit_cooldown <= 0) {
                pl->vx = b->vx * 8;
                pl->vy = 0;
                player_be_hurt(sp);
            }
        }
        obj_free(sys, obj);
        return;
    }
    b->course_pos += b->vx;
    b->y += b->vy;
    path_place_obj(&sp->path, obj);
    light_draw(sp, obj, 0x1EE2);
}

/* 0x060BD050: its owner gone, it rises. */
static void bolt_rises(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    if (light_lost(sys, user, obj))
        return;
    obj->b.y -= UNITS(2);
    light_draw(user, obj, 0x1EDA);
}

/* 0x060BCF58: grows over its owner's head as the lights come in. */
static void bolt_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    struct obj_body *o = &enemy_deref(sp, w0_s32(obj, 0))->b;
    if (!sp->gs.freeze)
        b->work0[CIRCLED_STATE] = o->work0[CIRCLED_STATE];
    if (sp->gs.freeze || (int8_t)o->work0[CIRCLED_STATE] < 0) {
        o->work0[CIRCLED_CALL] = 0;
        w0_set16(obj, CIRCLED_WAIT, 0);
        w0_set16(enemy_deref(sp, w0_s32(obj, 0)), CIRCLED_WAIT, 0);
        obj->handler = bolt_rises;
        obj->handler_id = 0x060BD050;
        b->y -= UNITS(2);
    } else {
        int in = 0;
        for (int i = 0; i < 8; i++)
            in += !(o->work0[CIRCLED_LIGHTS] >> i & 1);
        b->rot_x = (int16_t)(in * 32);
        int thrown = 0;
        if (o->work0[CIRCLED_CALL] == 2) {
            w0_set16(obj, CIRCLED_WAIT, (int16_t)(w0_s16(obj, CIRCLED_WAIT) + 1));
            thrown = w0_s16(obj, CIRCLED_WAIT) == 30;
        }
        if (thrown) {
            o->work0[CIRCLED_CALL] = 0;
            w0_set16(enemy_deref(sp, w0_s32(obj, 0)), CIRCLED_WAIT, 0);
            int32_t sn, cs;
            math_sincos(math_atan2(enemy_player_dist(sp, obj), sp->pl_obj->b.y - b->y), &sn, &cs);
            b->vx = cs * 16;
            b->vy = sn * 16;
            obj->handler = bolt_flies;
            obj->handler_id = 0x060BD080;
        } else {
            b->course_pos = o->course_pos;
            b->y = o->y - UNITS(64);
            b->course = o->course;
        }
    }
    path_place_obj(&sp->path, obj);
    if (stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(512)) < 0) {
        o->work0[CIRCLED_CALL] = 0;
        w0_set16(enemy_deref(sp, w0_s32(obj, 0)), CIRCLED_WAIT, 0);
        obj_free(sys, obj);
        return;
    }
    light_draw(sp, obj, 0x1EDA);
}

/* 0x060BCF38 */
static void bolt_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    obj->b.gfx = LIGHT_GFX;
    obj->b.frame = 0;
    obj->b.rot_x = 0;
    obj->b.gouraud = 0x1EDA;
    obj->handler = bolt_handler;
    obj->handler_id = 0x060BCF58;
}

/* ---- Splash Garden (PRG4P 0x060BCCA8) ----
 * Three balls go round it, which it throws up one after the other. */

#define JUGGLE_PHASE 5      /* obj+5: a step a tick; a ball's own place round it */
#define JUGGLE_MARE  8
/* work64 to work72: its balls. A ball's vz: whose it is, and vy's high byte: which, times four. */
enum juggle_state { FLOATS, JUGGLE_TURN, JUGGLE_THROW, JUGGLE_HELD, BALL_ROUND, BALL_BURSTS, JUGGLE_HUNT, JUGGLE_EAT, JUGGLE_FED };

static int32_t *juggler_ball(struct obj_body *b, int i) { return i == 0 ? &b->work64 : i == 1 ? &b->work68 : &b->work72; }

static void juggler_let_go(struct stage_play *sp, struct obj_node *obj)
{
    for (int i = 0; i < 3; i++) {
        struct obj_node *ball = enemy_deref(sp, *juggler_ball(&obj->b, i));
        if (ball)
            ball->b.vz = 0;
    }
}

void juggler_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct obj_body *b = &obj->b;
    b->work0[JUGGLE_MARE] = enemy_take_mare(obj);
    b->gouraud = 0x1B04;
    b->vx = 0x18000;
    enemy_state(obj, FLOATS, 127);
    b->work64 = b->work68 = b->work72 = 0;
    enemy_begin(user, obj);
}

/* What both it and its balls end with. */
static void juggler_show(struct stage_play *sp, struct obj_node *obj)
{
    spr_anim_step(sp, obj, enemy_script(sp, enemy_type_for(6, 0x060BCCA8), enemy_state_of(obj)));
    enemy_place_and_draw(sp, obj, UNITS(40));
}

static void ball_spiral_in(struct obj_sys *sys, struct obj_node *obj, void *user);
#define BALL_GONE_SCRIPT 0x060BB6E2

static struct obj_node *ball_owner(struct stage_play *sp, const struct obj_node *ball)
{
    return enemy_deref(sp, ball->b.vz);
}

/* 0x060BD2A8. 0 if it has drawn itself. */
static int ball_round(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    struct obj_node *owner = ball_owner(sp, obj);
    int which = (int8_t)((uint32_t)b->vy >> 24) / 4;
    if (!owner || *juggler_ball(&owner->b, which) != enemy_ref(sp, obj)) {
        enemy_state(obj, BALL_BURSTS, 41);
        return 1;
    }
    if (stage_paraloop_hit(sp, obj, 10) >= 0) {
        *juggler_ball(&owner->b, which) = 0;
        b->draw_flags = 0;
        b->rot_x = 0x100;
        sfx_play(3, 1, 47);                 /* 0x0603C4D4 */
        enemy_spiral_start(b, &sp->paraloop->b);
        obj->handler = ball_spiral_in;
        obj->handler_id = 0x060BD4FC;
        spr_anim_step(sp, obj, BALL_GONE_SCRIPT);
        stage_draw_billboard(sp, b);
        return 0;
    }
    if (owner->b.draw_flags & (HELD | DASHED)) {    /* they fly outwards */
        b->vx += b->vx >> 6;
        if ((uint32_t)b->vx > (uint32_t)UNITS(120)) {
            enemy_state(obj, BALL_BURSTS, 41);
            spr_anim_step(sp, obj, BALL_GONE_SCRIPT);
            stage_draw_billboard(sp, b);
            return 0;
        }
        b->work0[JUGGLE_PHASE] = (uint8_t)(b->work0[JUGGLE_PHASE] - 4);
    } else {
        b->vx = min32(b->vx + 0x4000, UNITS(50));
        /* it waits at its place until its owner's phase comes round to it */
        if (b->work0[JUGGLE_PHASE] == (uint8_t)(owner->b.work0[JUGGLE_PHASE] + 85 * which))
            b->work0[JUGGLE_PHASE]++;
        if (stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(20)) >= 0 && enemy_may_hurt(sp)) {
            enemy_throw_back(sp, 0x30000);
            enemy_state(obj, BALL_BURSTS, 41);
            sfx_play(3, 3, 12);             /* 0x060BD3FE */
        }
    }
    int32_t sn, cs;
    math_sincos((int16_t)(b->work0[JUGGLE_PHASE] << 8), &sn, &cs);
    int r = b->vx >> 16;
    b->course_pos = owner->b.course_pos + cs * r * 4;
    b->y = owner->b.y + sn * r * 4;
    b->course = owner->b.course;
    return 1;
}

/* 0x060BD28C */
static void ball_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (!sp->gs.freeze) {
        if (enemy_state_of(obj) == BALL_ROUND) {
            if (!ball_round(sp, obj))
                return;
        } else if (enemy_count_down(obj) < 0) {     /* 0x060BD460 */
            struct obj_node *owner = ball_owner(sp, obj);
            if (owner)
                *juggler_ball(&owner->b, (int8_t)((uint32_t)obj->b.vy >> 24) / 4) = 0;
            obj_free(sys, obj);
            return;
        }
    }
    juggler_show(sp, obj);
}

/* 0x060BD4FC */
static void ball_spiral_in(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (!enemy_spiral_step(&obj->b)) {
        obj_free(sys, obj);
        return;
    }
    spr_anim_step(sp, obj, BALL_GONE_SCRIPT);
    stage_draw_billboard(sp, &obj->b);
}

/* 0x060BD25C */
static void ball_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    obj->b.gfx = 0x060BA0C0;
    obj->b.rot_x = 0x100;
    obj->b.gouraud = 0x1B04;
    obj->b.work0[4] = 4 * BALL_ROUND;
    w0_set16(obj, 6, 180);
    obj->b.vx = UNITS(60);
    obj->handler = ball_handler;
    obj->handler_id = 0x060BD28C;
}

static void juggler_new_ball(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    struct obj_node *ball = stage_spawn(sp, OBJ_LIST_EFFECT, ball_init, 0x060BD25C);
    if (!ball)
        return;
    int right = b->vx > 0, i = 0;
    while (i < 2 && *juggler_ball(b, i))
        i++;
    *juggler_ball(b, i) = enemy_ref(sp, ball);
    ball->b.y = b->y;
    ball->b.course_pos = b->course_pos + (right ? UNITS(60) : -UNITS(60));
    ball->b.course = b->course;
    ball->b.work0[JUGGLE_PHASE] = right ? 0 : 0x80;
    ball->b.vz = enemy_ref(sp, obj);
    ball->b.vy = (int32_t)((uint32_t)(4 * i) << 24);
}

static void juggler_hunt(struct obj_node *obj, const struct alife *a)
{
    struct obj_body *b = &obj->b;
    if (enemy_count_down(obj) < 0) {
        enemy_state(obj, FLOATS, 127);
        return;
    }
    if (enemy_has_prey(a)) {
        enemy_state(obj, JUGGLE_EAT, 120);
        return;
    }
    if (!enemy_sees_prey(a)) {
        enemy_state(obj, FLOATS, 127);
        return;
    }
    b->y += a->seen->y > b->y ? 0x18000 : -0x18000;
    int32_t vx = 0x18000 + wave(b->work0[JUGGLE_PHASE]) * 4;
    if (!(a->contact & ALIFE_SEEN_AHEAD))
        vx = -vx;
    b->course_pos += vx;
    if (w0_s16(obj, 6) > 216 && (vx > 0 ? b->vx <= 0 : b->vx >= 0))
        enemy_state(obj, JUGGLE_TURN, 35);
}

/* 0x060BCD18 */
void juggler_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (sp->mare > b->work0[JUGGLE_MARE])
        juggler_let_go(sp, obj);
    if (enemy_not_now(sp, obj, b->work0[JUGGLE_MARE]))
        return;
    if (enemy_left_behind(sp, obj)) {
        enemy_free(sp, obj);
        return;
    }
    if (!sp->gs.freeze) {
        b->work0[JUGGLE_PHASE]++;
        if (stage_paraloop_hit(sp, obj, 20) >= 0 || b->draw_flags & DASHED)
            juggler_let_go(sp, obj);
        if (enemy_loop(sp, obj)) {
            spr_anim_step(sp, obj, 0x060BB626);
            stage_draw_billboard(sp, b);
            return;
        }
        if (b->draw_flags & DASHED) {
            enemy_knock(sys, sp, obj);
            return;
        }
        if (b->draw_flags & HELD && enemy_state_of(obj) != JUGGLE_HELD)
            enemy_state(obj, JUGGLE_HELD, 180);
        touch_add(&sp->touch, obj, 40, 0x100);
        struct alife *a = alife_of(sp, obj);
        switch (enemy_state_of(obj)) {
        case FLOATS:
            if (enemy_count_down(obj) < 0) {
                enemy_state(obj, JUGGLE_TURN, 35);
                if (!b->work64 || !b->work68 || !b->work72)
                    enemy_state(obj, JUGGLE_THROW, 99);
            }
            if (enemy_has_prey(a)) {
                enemy_state(obj, JUGGLE_EAT, 120);
                break;
            }
            if (enemy_hungry(a) && enemy_sees_prey(a)) {
                enemy_state(obj, JUGGLE_HUNT, 240);
                break;
            }
            b->course_pos += b->vx;
            b->y += wave(2 * b->work0[JUGGLE_PHASE]) * 4;
            break;
        case JUGGLE_TURN:
            if (enemy_count_down(obj) < 0) {
                b->vx = -b->vx;
                enemy_state(obj, FLOATS, 127);
            }
            b->y += wave(2 * b->work0[JUGGLE_PHASE]) * 4;
            break;
        case JUGGLE_THROW:
            if (enemy_count_down(obj) < 0)
                enemy_state(obj, JUGGLE_TURN, 35);
            if (w0_s16(obj, 6) == 39)
                juggler_new_ball(sp, obj);
            break;
        case JUGGLE_HELD:
            if (enemy_count_down(obj) < 0) {
                b->rot_z = 0;
                b->vx = 0x18000;
                enemy_state(obj, FLOATS, 127);
            }
            break;
        case JUGGLE_HUNT:
            juggler_hunt(obj, a);
            break;
        case JUGGLE_EAT: {
            int ate = enemy_eat(obj, a, enemy_count_down(obj));
            if (ate != EATING)
                enemy_state(obj, ate == FULL ? JUGGLE_FED : FLOATS, ate == FULL ? 120 : 127);
            break;
        }
        case JUGGLE_FED:
            if (enemy_count_down(obj) < 0)
                enemy_state(obj, FLOATS, 127);
            break;
        }
    }
    juggler_show(sp, obj);
}

/* ---- Soft Museum (PRG5P 0x060BC542) ----
 * It flies along beside the player, holds out a chip in front of them, and when they pass it
 * goes after them and bounces about until it hits. */

#define LURE_PHASE 5
#define LURE_MARE  8
#define LURE_NUDGE 9        /* obj+9: units it has still to move up or down */
#define LURE_COUNT 10       /* a second count */
/* work64: its chip; vz: how far the player was. The chip's work64: whose it is. */
enum lure_state {
    LURE_FLOATS, LURE_TURN, LURE_PASSES, LURE_STOPS, LURE_WAITS, LURE_CHASES, LURE_NEARS, LURE_BOUNCES,
    LURE_HELD, LURE_HUNT, LURE_EAT, LURE_FED,
};

static void lure_state(struct obj_node *obj, enum lure_state state, int ticks)
{
    enemy_state(obj, state, ticks);
    obj->b.work0[LURE_PHASE] = 0;
}

static void lure_float(struct obj_node *obj)
{
    obj->b.vx = 0x20000;
    lure_state(obj, LURE_FLOATS, 120);
    w0_set16(obj, LURE_COUNT, 63);
}

void lurer_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    obj->b.work0[LURE_MARE] = enemy_take_mare(obj);
    obj->b.gouraud = 0x1B04;
    lure_float(obj);
    enemy_begin(user, obj);
}

/* 0x060BD134 */
static void lure_chip_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (enemy_far(sp, obj))
        return;
    if (!sp->gs.freeze) {
        const struct obj_node *owner = enemy_deref(sp, obj->b.work64);
        if (!owner || owner->b.work64 != enemy_ref(sp, obj)) {
            obj_free(sys, obj);
            return;
        }
    }
    spr_anim_step(sp, obj, 0x060BC524);
    if (sp->gs.draw_pass)
        enemy_draw_unscaled(sp, &obj->b);
}

/* 0x060BD118 */
static void lure_chip_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    obj->b.gfx = CHIP_FRAMES;
    obj->b.rot_x = 0x100;
    obj->b.gouraud = 0x1B04;
    obj->handler = lure_chip_handler;
    obj->handler_id = 0x060BD134;
}

static void lure_step_on(struct obj_body *b)
{
    b->work0[LURE_PHASE] += 8;
    b->course_pos += b->vx + wave(b->work0[LURE_PHASE] + 48) * (int16_t)(b->vx >> 14);
    b->y += b->vy + wave(b->work0[LURE_PHASE] + 80) * (int16_t)(b->vy >> 14);
}

static void lurer_floats(struct stage_play *sp, struct obj_node *obj, const struct alife *a)
{
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    w0_set16(obj, LURE_COUNT, (int16_t)(w0_s16(obj, LURE_COUNT) - 1));
    if (w0_s16(obj, LURE_COUNT) < 0) {
        b->work0[4] = 4 * LURE_TURN;
        b->anim_index = b->anim_timer = b->work0[LURE_PHASE] = 0;
        w0_set16(obj, LURE_COUNT, 23);
    }
    if (enemy_count_down(obj) < 0) {
        w0_set16(obj, 6, 0);
        int32_t d = enemy_player_dist(sp, obj);
        if (!pl->work0[6] && (pl->vx > 0x30000 || pl->vx < -0x30000) && d <= UNITS(200) && d >= -UNITS(200)) {
            b->vx = pl->vx >= 0 ? 0x50000 : -0x50000;
            b->vy = (int16_t)((pl->y + (pl->y > b->y ? UNITS(80) : -UNITS(80)) - b->y) >> 16) * 1024;
            lure_state(obj, LURE_PASSES, 60);
            return;
        }
    }
    if (enemy_has_prey(a))
        lure_state(obj, LURE_EAT, 120);
    if (w0_s16(obj, 6) > 108 && enemy_hungry(a) && enemy_sees_prey(a))
        lure_state(obj, LURE_HUNT, 240);
    b->work0[LURE_PHASE] += 8;
    b->course_pos += b->vx + wave(b->work0[LURE_PHASE] + 48) * 8;
    b->y += wave(b->work0[LURE_PHASE] + 80) * 4;
}

static void lurer_hunt(struct obj_node *obj, const struct alife *a)
{
    struct obj_body *b = &obj->b;
    if (enemy_count_down(obj) < 0) {
        lure_float(obj);
        return;
    }
    if (enemy_has_prey(a)) {
        lure_state(obj, LURE_EAT, 120);
        return;
    }
    if (!enemy_sees_prey(a)) {
        lure_float(obj);
        return;
    }
    int ahead = a->contact & ALIFE_SEEN_AHEAD;
    b->work0[LURE_PHASE] += 16;
    b->y += b->vy + wave(b->work0[LURE_PHASE] + 80) * (a->seen->y > b->y ? 4 : -4);
    /* the game adds what is meant for the course to the height as well */
    b->y += b->vy + wave(b->work0[LURE_PHASE] + 48) * (ahead ? 4 : -4);
    if (w0_s16(obj, 6) > 216 && (ahead ? b->vx <= 0 : b->vx >= 0)) {
        lure_state(obj, LURE_TURN, 23);
        w0_set16(obj, LURE_COUNT, 23);
    }
}

static void lurer_waits(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    if (enemy_count_down(obj) < 0)
        w0_set16(obj, 6, 0);
    int count = w0_s16(obj, LURE_COUNT) - 1;
    w0_set16(obj, LURE_COUNT, (int16_t)count);
    int32_t was = b->vz, d = enemy_player_dist(sp, obj);
    b->vz = d;
    if (!w0_s16(obj, 6) && d <= UNITS(400) && d >= -UNITS(400) && (was ^ d) < 0) {
        b->work64 = 0;
        sfx_play(3, 3, 6);                  /* 0x060BCC20 */
        lure_state(obj, LURE_CHASES, 35);
        return;
    }
    int32_t up = b->y - sp->pl_obj->b.y;
    int off = 120 - (up < 0 ? -up >> 16 : up >> 16);
    if (!(count & 31) && d < UNITS(100) && d > -UNITS(100) && off > 0) {
        b->work0[LURE_NUDGE] = (uint8_t)((up > 0 ? off : -off) >> 3);
    } else if (!(count & 35)) {
        b->course_pos += count & 4 ? -0x30000 : 0x30000;
    }
    int nudge = (int8_t)b->work0[LURE_NUDGE];
    if (nudge) {
        nudge += nudge > 0 ? -1 : 1;
        b->work0[LURE_NUDGE] = (uint8_t)nudge;
        b->y += UNITS(nudge);
    }
}

static void lurer_bounces(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    int32_t d = enemy_player_dist(sp, obj);
    if (d > UNITS(250) || d < -UNITS(250) || enemy_count_down(obj) < 0) {
        lure_float(obj);
        return;
    }
    b->course_pos += b->vx;
    b->vy += 0x4000;
    b->y += b->vy;
    int32_t y = b->y;
    if (b->vy > 0x90000) {
        b->vy = -0x60000;
        sfx_play(3, 3, 7);                  /* 0x060BCEB4 */
    }
    if (y > sp->pl_obj->b.y + UNITS(50)) {
        b->vy = -0x60000;
        sfx_play(3, 3, 7);                  /* 0x060BCEE4 */
    }
    if (stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(35)) >= 0 && enemy_may_hurt(sp)) {
        enemy_throw_back(sp, 0x50000);
        b->vy = 0;
        lure_float(obj);
    }
}

static void lurer_act(struct stage_play *sp, struct obj_node *obj, struct alife *a)
{
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    switch (enemy_state_of(obj)) {
    case LURE_FLOATS:
        lurer_floats(sp, obj, a);
        break;
    case LURE_TURN:
        w0_set16(obj, LURE_COUNT, (int16_t)(w0_s16(obj, LURE_COUNT) - 1));
        if (w0_s16(obj, LURE_COUNT) < 0) {
            b->vx = -b->vx;
            b->work0[4] = 4 * LURE_FLOATS;
            b->anim_index = b->anim_timer = b->work0[LURE_PHASE] = 0;
            w0_set16(obj, LURE_COUNT, 63);
        }
        break;
    case LURE_PASSES:
        if (enemy_count_down(obj) < 0) {
            lure_state(obj, LURE_STOPS, 35);
            sfx_play(3, 3, 5);              /* 0x060BCAFA */
        }
        lure_step_on(b);
        break;
    case LURE_STOPS:
        if (enemy_count_down(obj) < 0) {
            struct obj_node *chip = stage_spawn(sp, OBJ_LIST_EFFECT, lure_chip_init, 0x060BD118);
            if (chip) {
                chip->b.x = b->x;
                chip->b.y = b->y;
                chip->b.z = b->z;
                chip->b.work64 = enemy_ref(sp, obj);
                b->work64 = enemy_ref(sp, chip);
            }
            lure_state(obj, LURE_WAITS, 180);
        }
        b->vx -= b->vx >> 5;
        b->course_pos += b->vx;
        break;
    case LURE_WAITS:
        lurer_waits(sp, obj);
        break;
    case LURE_CHASES:
        if (enemy_count_down(obj) < 0) {
            b->vx += b->vx >> 1;
            b->vy = (int16_t)((pl->y + (pl->y > b->y ? UNITS(50) : -UNITS(50)) - b->y) >> 16) * 512;
            lure_state(obj, LURE_NEARS, 30);
            break;
        }
        b->vx = pl->vx - (pl->vx >> 2);
        b->course_pos += b->vx;
        break;
    case LURE_NEARS:
        if (enemy_count_down(obj) < 0) {
            int32_t d = enemy_player_dist(sp, obj);
            if (d <= UNITS(20) && d >= -UNITS(20)) {
                b->vx += d >= 0 ? 0x10000 : -0x10000;
                lure_state(obj, LURE_NEARS, 15);
                break;
            }
            b->vx >>= 1;
            b->vy = -0x60000;
            lure_state(obj, LURE_BOUNCES, 127);
            sfx_play(3, 3, 7);              /* 0x060BCDB6 */
            break;
        }
        lure_step_on(b);
        break;
    case LURE_BOUNCES:
        lurer_bounces(sp, obj);
        break;
    case LURE_HELD:
        if (enemy_count_down(obj) < 0) {
            b->rot_z = 0;
            lure_float(obj);
        }
        break;
    case LURE_HUNT:
        lurer_hunt(obj, a);
        break;
    case LURE_EAT: {
        int ate = enemy_eat(obj, a, enemy_count_down(obj));
        if (ate == FULL)
            lure_state(obj, LURE_FED, 120);
        else if (ate == EATEN)
            lure_float(obj);
        break;
    }
    case LURE_FED:
        if (enemy_count_down(obj) < 0)
            lure_float(obj);
        break;
    }
}

/* 0x060BC5B0 */
void lurer_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (enemy_not_now(sp, obj, b->work0[LURE_MARE]))
        return;
    if (enemy_left_behind(sp, obj)) {
        enemy_free(sp, obj);
        return;
    }
    if (enemy_far(sp, obj))
        return;
    const struct enemy_type *type = enemy_type_of(sp, obj);
    if (!sp->gs.freeze) {
        if (enemy_loop(sp, obj)) {
            b->work64 = 0;
            spr_anim_step(sp, obj, enemy_script(sp, type, LURE_HELD));
            stage_draw_billboard(sp, b);
            return;
        }
        if (enemy_state_of(obj) != LURE_BOUNCES) {
            if (b->draw_flags & DASHED) {
                enemy_knock(sys, sp, obj);
                return;
            }
            if (b->draw_flags & HELD) {
                b->work64 = 0;
                if (enemy_state_of(obj) == LURE_WAITS)
                    sfx_play(3, 3, 6);      /* 0x060BC76C */
                if (enemy_state_of(obj) != LURE_HELD)
                    lure_state(obj, LURE_HELD, 180);
            }
            touch_add(&sp->touch, obj, 40, 0x100);
        }
        lurer_act(sp, obj, alife_of(sp, obj));
    }
    spr_anim_step(sp, obj, enemy_script(sp, type, enemy_state_of(obj)));
    enemy_place_and_draw(sp, obj, UNITS(40));
    if (sp->gs.draw_pass && enemy_state_of(obj) == LURE_WAITS) {
        struct obj_node *chip = enemy_deref(sp, b->work64);
        if (chip && chip->b.work64 == enemy_ref(sp, obj)) {
            chip->b.x = b->x;
            chip->b.y = b->y;
            chip->b.z = b->z;
        }
    }
}

/* ---- Stick Canyon (PRG6P 0x060B9CC4) ----
 * A second one hangs under it, with two rows of sparks between them. Who flies through
 * between the two loses their dash. */

#define DANGLE_PHASE  5
#define DANGLE_SPARKS 8     /* obj+8: do they go? */
#define DANGLE_MARE   9
#define DANGLE_COUNT  10    /* obj+10; of the second one: is it on the ground? */
/* work16: ticks until it may catch the player again; work64: what hangs from this one, the
 * second one or the sparks, and work68: what it hangs from. work72: how far apart they are. */
enum dangle_state { DANGLE_FLOATS, DANGLE_HELD, DANGLE_HUNT, DANGLE_EAT, DANGLE_FED };
enum { HANGING, FALLING };

#define DANGLE_GFX 0x060B7CA4

static void second_init(struct obj_sys *sys, struct obj_node *obj, void *user);
static void row_init(struct obj_sys *sys, struct obj_node *obj, void *user);
static void shock_init(struct obj_sys *sys, struct obj_node *obj, void *user);

static struct obj_node *hang(struct stage_play *sp, struct obj_node *from, obj_handler_fn init, uint32_t id,
                             int32_t down, int32_t back)
{
    struct obj_node *o = stage_spawn(sp, OBJ_LIST_EFFECT, init, id);
    if (!o)
        return NULL;
    o->b.x = from->b.x;
    o->b.y = from->b.y + down;
    o->b.z = from->b.z;
    o->b.course_pos = from->b.course_pos - back;
    o->b.course = from->b.course;
    o->b.work0[DANGLE_MARE] = from->b.work0[DANGLE_MARE];
    o->b.work68 = enemy_ref(sp, from);
    from->b.work64 = enemy_ref(sp, o);
    return o;
}

void dangler_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    b->work0[DANGLE_MARE] = enemy_take_mare(obj);
    b->gouraud = 0x1B04;
    b->work16 = 0;
    b->work0[DANGLE_SPARKS] = 1;
    b->work64 = b->work68 = 0;
    enemy_state(obj, DANGLE_FLOATS, 0);
    hang(sp, obj, second_init, 0x060BA2FC, UNITS(140), 0);
    enemy_begin(sp, obj);
}

/* What hangs from it falls. */
static void dangler_let_go(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_node *second = enemy_deref(sp, obj->b.work64);
    if (second)
        second->b.work68 = 0;
}

/* Is the player between the two? */
static int dangler_catches(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    struct obj_node *second = enemy_deref(sp, b->work64);
    b->vx = enemy_player_dist(sp, obj);
    if (pl->work0[6] || !second || ((pl->y - second->b.y) ^ (pl->y - b->y)) >= 0)
        return 0;
    int32_t eighth = (second->b.y - b->y) >> 3, dy = pl->y - b->y;
    int down = 0;
    while (down < 7) {
        dy -= eighth;
        if ((dy ^ eighth) < 0)
            break;
        down++;
    }
    int32_t d = path_dist(&sp->path, b->course, b->course_pos, second->b.course, second->b.course_pos);
    int32_t there = (int32_t)((uint32_t)d * (uint32_t)down) >> 3;
    return b->vx <= there + UNITS(10) && b->vx >= there - UNITS(10);
}

static void dangler_hunt(struct obj_node *obj, const struct alife *a)
{
    struct obj_body *b = &obj->b;
    if (enemy_count_down(obj) < 0) {
        enemy_state(obj, DANGLE_FLOATS, 127);
    } else if (enemy_has_prey(a)) {
        enemy_state(obj, DANGLE_EAT, 120);
    } else if (!enemy_sees_prey(a)) {
        enemy_state(obj, DANGLE_FLOATS, 127);
    } else {
        b->y += a->seen->y > b->y ? 0x18000 : -0x18000;
        b->vx = a->contact & ALIFE_SEEN_AHEAD ? 0x18000 : -0x18000;
        b->course_pos += b->vx;
    }
}

static void dangler_floats(struct stage_play *sp, struct obj_node *obj, const struct alife *a)
{
    struct obj_body *b = &obj->b;
    b->course_pos += wave(b->work0[DANGLE_PHASE]) * 8;
    b->work0[DANGLE_COUNT]++;
    b->y += wave(b->work0[DANGLE_PHASE] + b->work0[DANGLE_COUNT]) * 8;
    int32_t top, floor;
    ground_height(&sp->ground, b->x, b->z, b->y, &top, &floor);
    if (b->y > floor - UNITS(360))
        b->y -= 0x4000;
    if (enemy_has_prey(a))
        enemy_state(obj, DANGLE_EAT, 120);
    if (enemy_hungry(a) && enemy_sees_prey(a))
        enemy_state(obj, DANGLE_HUNT, 180);
}

/* 0x060B9D7C. (While NiGHTS is a magnet, D_060446C8, it would be pulled along instead:
 * 0x060BDB08, not ported.) */
void dangler_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (sp->mare > b->work0[DANGLE_MARE])
        dangler_let_go(sp, obj);
    if (enemy_not_now(sp, obj, b->work0[DANGLE_MARE]))
        return;
    if (enemy_left_behind(sp, obj)) {
        dangler_let_go(sp, obj);
        enemy_free(sp, obj);
        return;
    }
    const struct enemy_type *type = enemy_type_of(sp, obj);
    if (!sp->gs.freeze) {
        b->work0[DANGLE_PHASE] += 2;
        if (--b->work16 < 0)
            b->work16 = 0;
        b->work0[DANGLE_SPARKS] = 1;
        if (enemy_loop(sp, obj)) {
            b->work0[DANGLE_SPARKS] = 0;
            dangler_let_go(sp, obj);
            spr_anim_step(sp, obj, enemy_script(sp, type, DANGLE_HELD));
            stage_draw_billboard(sp, b);
            return;
        }
        if (b->draw_flags & DASHED) {
            b->work0[DANGLE_SPARKS] = 0;
            dangler_let_go(sp, obj);
            enemy_knock(sys, sp, obj);
            return;
        }
        if (b->draw_flags & HELD) {
            b->work0[DANGLE_SPARKS] = 0;
            if (enemy_state_of(obj) != DANGLE_HELD)
                enemy_state(obj, DANGLE_HELD, 180);
        }
        touch_add(&sp->touch, obj, 40, 0x100);
        if (enemy_state_of(obj) != DANGLE_HELD && !b->work16 && dangler_catches(sp, obj)) {
            b->work16 = 60;
            stage_spawn(sp, OBJ_LIST_EFFECT, shock_init, 0x060BA7A4);
            sfx_play(3, 3, 18);             /* 0x060BA024 */
        }
        struct alife *a = alife_of(sp, obj);
        switch (enemy_state_of(obj)) {
        case DANGLE_FLOATS:
            dangler_floats(sp, obj, a);
            break;
        case DANGLE_HELD:
            if (enemy_count_down(obj) < 0) {
                b->rot_z = 0;
                enemy_state(obj, DANGLE_FLOATS, 127);
            }
            break;
        case DANGLE_HUNT:
            dangler_hunt(obj, a);
            break;
        case DANGLE_EAT: {
            int ate = enemy_eat(obj, a, enemy_count_down(obj));
            if (ate != EATING)
                enemy_state(obj, ate == FULL ? DANGLE_FED : DANGLE_FLOATS, ate == FULL ? 120 : 127);
            break;
        }
        case DANGLE_FED:
            if (enemy_count_down(obj) < 0)
                enemy_state(obj, DANGLE_FLOATS, 127);
            break;
        }
    }
    spr_anim_step(sp, obj, enemy_script(sp, type, enemy_state_of(obj)));
    enemy_place_and_draw(sp, obj, UNITS(40));
}

/* Has what it hangs from let go of it, for another? Then so does it, and is freed. */
static int hangs_loose(struct obj_sys *sys, struct stage_play *sp, struct obj_node *obj)
{
    struct obj_node *from = enemy_deref(sp, obj->b.work68);
    int32_t self = enemy_ref(sp, obj);
    if (!from || from->b.work64 == self)
        return 0;
    struct obj_node *below = enemy_deref(sp, obj->b.work64);
    if (below && below->b.work68 == self)
        below->b.work68 = 0;
    obj_free(sys, obj);
    return 1;
}

static void second_draw(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    if (!sp->gs.draw_pass)
        return;
    spr_anim_step(sp, obj, 0x060B8A1A);
    path_place_obj(&sp->path, obj);
    b->work0[DANGLE_COUNT] = enemy_keep_clear(sp, obj, &b->y, UNITS(40)) > 0;
    if (!stage_drawing(sp))
        return;
    for (int side = 1; side >= -1; side -= 2) {
        mtx_push(&sp->ms);
        mtx_translate(&sp->ms, b->x, b->y, b->z);
        mtx_rot_y(&sp->ms, b->rot_y);
        mtx_translate(&sp->ms, 0, 0, side * 0x4FCCCC);
        stage_draw_billboard_unscaled(sp, b);
        mtx_pop(&sp->ms);
    }
}

/* 0x060BA37C: the second one. */
static void second_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (!sp->gs.freeze) {
        if (hangs_loose(sys, sp, obj) || sp->mare != b->work0[DANGLE_MARE])
            return;
        const struct obj_node *from = enemy_deref(sp, b->work68);
        if (enemy_state_of(obj) == HANGING && !from) {
            struct obj_node *row = enemy_deref(sp, b->work64);
            if (row)
                row->b.work68 = 0;
            b->work0[4] = 4 * FALLING;
            b->vy = -0x50000;
        }
        if (enemy_state_of(obj) == HANGING) {
            int32_t d = path_dist(&sp->path, b->course, b->course_pos, from->b.course, from->b.course_pos);
            if (d > UNITS(400))
                d = b->work72;
            b->work72 = d;
            b->course_pos += d >> (b->work0[DANGLE_COUNT] ? 7 : 5);
            b->y += (from->b.y + UNITS(140) - b->y) >> 5;
        } else {
            b->course_pos += b->work72 >> 4;
            b->vy += 0x2000;
            b->y += b->vy;
            if (b->vy > UNITS(20)) {
                obj_free(sys, obj);
                return;
            }
        }
    }
    second_draw(sp, obj);
}

/* 0x060BA2FC */
static void second_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct obj_body *b = &obj->b;
    b->gfx = DANGLE_GFX;
    b->rot_x = 0x100;
    b->gouraud = 0x1B04;
    b->work0[DANGLE_COUNT] = 0;
    b->work64 = 0;
    hang(user, obj, row_init, 0x060BA544, UNITS(20), UNITS(10));
    obj->handler = second_handler;
    obj->handler_id = 0x060BA37C;
}

static void row_spark(struct stage_play *sp, struct obj_body *b, int i)
{
    b->frame = (int16_t)(41 + (b->work0[DANGLE_SPARKS] ? (be16(b->work0 + 6) + i) & 3 : 0));
    stage_draw_sprite(sp, b);
}

/* 0x060BA56C: the sparks: between the two on both sides, and along the second one.
 * vx, vy, vz: where the upper one is. */
static void row_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (!sp->gs.freeze) {
        if (hangs_loose(sys, sp, obj) || sp->mare != b->work0[DANGLE_MARE])
            return;
        if (enemy_state_of(obj) == HANGING) {
            enemy_count_down(obj);
            const struct obj_node *second = enemy_deref(sp, b->work68);
            const struct obj_node *first = second ? enemy_deref(sp, second->b.work68) : NULL;
            if (second) {
                b->course_pos = second->b.course_pos - UNITS(10);
                b->y = second->b.y + UNITS(20);
                b->course = second->b.course;
            }
            if (first) {
                b->vx = first->b.x;
                b->vy = first->b.y + UNITS(40);
                b->vz = first->b.z;
                b->work72 = -second->b.work72;
                b->work0[DANGLE_SPARKS] = first->b.work0[DANGLE_SPARKS];
            } else {
                b->work0[4] = 4 * FALLING;
            }
        }
        if (enemy_state_of(obj) == FALLING) {
            b->work0[DANGLE_SPARKS] = 0;
            b->rot_x = (int16_t)(b->rot_x - 4);
            if (!b->rot_x) {
                obj_free(sys, obj);
                return;
            }
        }
    }
    if (!sp->gs.draw_pass)
        return;
    path_place_obj(&sp->path, obj);
    if (!stage_drawing(sp))
        return;
    for (int side = 1; side >= -1; side -= 2) {
        mtx_push(&sp->ms);
        mtx_translate(&sp->ms, b->vx, b->vy, b->vz);
        mtx_rot_y(&sp->ms, b->rot_y);
        for (int i = 7; i; i--) {
            mtx_translate(&sp->ms, b->work72 >> 3, (b->y - b->vy) >> 3, side * 0x9F999);
            row_spark(sp, b, i);
        }
        mtx_pop(&sp->ms);
    }
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_rot_y(&sp->ms, b->rot_y);
    mtx_translate(&sp->ms, UNITS(10), 0, -0x4FCCCC);
    for (int i = 7; i; i--) {
        mtx_translate(&sp->ms, 0, 0, 0x13F333);
        row_spark(sp, b, i);
    }
    mtx_pop(&sp->ms);
}

/* 0x060BA544 */
static void row_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    obj->b.gfx = DANGLE_GFX;
    obj->b.rot_x = 0x100;
    obj->b.gouraud = 0x1B04;
    obj->b.work64 = 0;
    obj->b.work0[DANGLE_SPARKS] = 1;
    obj->handler = row_handler;
    obj->handler_id = 0x060BA56C;
}

/* 0x060BA8E0: a spark about the player. */
static void shock_spark_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    if (!sp->gs.freeze) {
        if (enemy_count_down(obj) < 0) {
            obj_free(sys, obj);
            return;
        }
        int16_t at = (int16_t)(b->work64 >> 16);
        b->vx += b->vx >> 1;
        b->vy += b->vy >> 1;
        b->vz += b->vz >> 1;
        b->x = pl->x + b->vx + at * 64;
        b->y = pl->y + b->vy + (at < 0 ? -64 : 0);
        b->z = pl->z + b->vz + (int16_t)((uint16_t)at << 8 | (uint16_t)at >> 8) * 64;
    }
    if (!sp->gs.draw_pass)
        return;
    spr_anim_step(sp, obj, 0x060B8A44);
    enemy_draw_unscaled(sp, b);
}

/* 0x060BA898 */
static void shock_spark_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct obj_body *b = &obj->b;
    b->gfx = DANGLE_GFX;
    b->gouraud = 0x1B04;
    w0_set16(obj, 6, 25);
    uint32_t r = stage_math_rand(user);
    b->rot_z = (int16_t)r;
    b->work64 = (int32_t)r;
    b->vx = (int8_t)r;
    b->vy = (int8_t)(r >> 8);
    b->vz = (int8_t)(r >> 16);
    obj->handler = shock_spark_handler;
    obj->handler_id = 0x060BA8E0;
}

/* 0x060BA7B8: for two seconds NiGHTS' dash drains away. */
static void shock_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    const struct obj_body *pl = &sp->pl_obj->b;
    if (pl->work0[6] || enemy_count_down(obj) < 0) {
        if (!pl->work0[6])
            sp->dash_stock = 0;
        obj_free(sys, obj);
        return;
    }
    if (sp->dash_stock)
        sp->dash_stock--;
    light_request(&sp->light, 0, 3, 95);
    if (w0_s16(obj, 6) & 3)
        return;
    struct obj_node *spark = stage_spawn(sp, OBJ_LIST_EFFECT, shock_spark_init, 0x060BA898);
    int32_t r = (int32_t)stage_math_rand(sp);
    if (!spark)
        return;
    spark->b.x = pl->x + (int16_t)r * 64;
    spark->b.y = pl->y + (r >> 16) * 64;
    spark->b.z = pl->z + (int16_t)((uint32_t)r >> 24 | ((uint32_t)r >> 8 & 0xFF00u)) * 64;
}

/* 0x060BA7A4 */
static void shock_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    w0_set16(obj, 6, 120);
    obj->handler = shock_handler;
    obj->handler_id = 0x060BA7B8;
}

/* ---- Textures ---- */

static void frames_textures(const struct stage_play *sp, uint32_t gfx, unsigned first, unsigned n,
                            void (*upload)(const struct tex_entry *))
{
    for (unsigned i = first; i < first + n; i++)
        stage_sprite_frame(sp, gfx, i, upload);
}

void dream_enemy_textures(const struct stage_play *sp, const struct enemy_type *type,
                          void (*upload)(const struct tex_entry *))
{
    switch (type->motion) {
    case HOVER:
        for (unsigned i = 0; i < 4; i++) {
            const uint8_t *id = stage_mem(sp, HOVER_COLOURS + 2 * i, 2);
            if (id && be16(id) && be16(id) <= sp->tex.n_sprite)
                upload(&sp->tex.sprite[be16(id) - 1]);
        }
        break;
    case HOP:
        frames_textures(sp, 0x060BA704, 0, 24, upload);
        for (unsigned i = 0; i < 4; i++) {
            const uint8_t *gfx = stage_mem(sp, SNOW_PIECES + 4 * i, 4);
            if (gfx)
                frames_textures(sp, be32(gfx), 0, 1, upload);
        }
        break;
    case CIRCLED:
        frames_textures(sp, LIGHT_GFX, 0, 2, upload);
        break;
    case DANGLE:
        frames_textures(sp, DANGLE_GFX, 41, 4, upload);
        break;
    }
}
