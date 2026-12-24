/* The Ideya Capture (asm/game/0603EF88.s): it comes when the mare begins, takes the
 * player's blue chips, and breaks at 20, giving up its Ideya. */
#include "stage_internal.h"

#include "be.h"
#include "sfx.h"
#include "sprite.h"

/* The fields: work0+0 how far it bobs, 16.16; +4 its scale, 16.16; +8 a timer;
 * +10 the petals left, a bit each; +11 how white it is; +12 the petals' turn;
 * anim_index its colours; work16 and color the scale's speed, 16.16; gfx where
 * it is in its poses, 16.16; work64 the height it was placed at. */
#define BOB     0
#define SCALE   4
#define TIMER   8
#define PETALS  10
#define WHITE   11
#define TURN    12

#define ONE             0x10000
#define SHADING         0x1A98
#define ABOVE           (192 << 16)     /* the player's place, over the Capture's */
#define PARTS           0x060886CCu     /* 3 petals, then the other 4 parts */
#define THIRD_OF_TURN   0x5555
#define PALETTE_ID      250             /* 0x060ED7D0 in the models' textures */

/* The poses: how many, then (pose, how fast to the next) pairs. */
#define POSES_APPEAR    0x06040068u
#define POSES_IDLE      0x06040094u
#define POSES_TAKE      0x060400B0u

/* ---- Poses ---- */

/* On to where the poses are at speed (16.16), going back `loop` poses at the end.
 * Returns the pose it is at. */
static int step_poses(struct stage_play *sp, struct obj_node *obj, uint32_t poses, int32_t speed, int loop)
{
    const uint8_t *p = stage_mem(sp, poses, 4);
    int last = p ? (int)be32(p) - 1 : 0;
    int32_t at = (int32_t)obj->b.gfx;
    p = stage_mem(sp, poses + 4 + 8u * (unsigned)(at >> 16), 8);
    at += p ? math_fxmul((int32_t)be32(p + 4), speed) : 0;
    if (loop && at >= last << 16)
        at -= loop << 16;
    obj->b.gfx = (uint32_t)at;
    sp->capture_pose.poses = poses;
    sp->capture_pose.at = at;
    int32_t s, c;
    math_sincos((int16_t)(at >> 1), &s, &c);
    w0_set32(obj, BOB, -s * 32);
    return at >> 16;
}

/* func_06041C82: the part's points, `fraction` of the way from pose a to b. */
static const uint8_t *part_points(struct stage_play *sp, uint32_t a, uint32_t b, unsigned size,
                                  int32_t fraction, uint8_t *buf)
{
    const uint8_t *from = gmem_at(&sp->mem, a, size), *to = gmem_at(&sp->mem, b, size);
    if (!from || !to)
        return NULL;
    if (a == b || !fraction)
        return from;
    for (unsigned k = 0; k < size; k += 4) {
        uint32_t x = be32(from + k);
        uint32_t v = x + (uint32_t)math_fxmul((int32_t)(be32(to + k) - x), fraction);
        buf[k] = (uint8_t)(v >> 24);
        buf[k + 1] = (uint8_t)(v >> 16);
        buf[k + 2] = (uint8_t)(v >> 8);
        buf[k + 3] = (uint8_t)v;
    }
    return buf;
}

/* Draws one of the parts as last posed, with the top matrix. */
static void draw_capture_part(struct stage_play *sp, int part)
{
    uint32_t poses = sp->capture_pose.poses;
    int32_t at = sp->capture_pose.at;
    uint8_t buf[24 * 12];
    const uint8_t *count = gmem_at(&sp->mem, poses, 4), *parts = gmem_at(&sp->mem, PARTS, 28);
    if (!count || !parts)
        return;
    unsigned pose = (unsigned)at >> 16, next = pose < be32(count) - 1 ? pose + 1 : pose;
    const uint8_t *a = gmem_at(&sp->mem, poses + 4 + 8 * pose, 4), *b = gmem_at(&sp->mem, poses + 4 + 8 * next, 4);
    if (!a || !b)
        return;
    uint32_t model = be32(parts + 4 * part);
    const uint8_t *header = gmem_at(&sp->mem, model, 20);
    a = gmem_at(&sp->mem, be32(a) + 4u * (unsigned)part, 4);
    b = gmem_at(&sp->mem, be32(b) + 4u * (unsigned)part, 4);
    if (!header || !a || !b || be32(header + 4) * 12 > sizeof buf)
        return;
    const uint8_t *points = part_points(sp, be32(a), be32(b), be32(header + 4) * 12, at & 0xFFFF, buf);
    if (points)
        stage_draw_model_points(sp, model, SHADING, points);
}

void capture_draw(struct stage_play *sp, const struct obj_node *obj)
{
    const struct obj_body *b = &obj->b;
    int32_t scale = w0_s32(obj, SCALE);
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y - (152 << 16) + (w0_s32(obj, BOB) >> 2), b->z);
    mtx_rot_y(&sp->ms, b->rot_y);
    mtx_rot_z(&sp->ms, b->rot_z);
    mtx_scale(&sp->ms, scale, scale, scale);
    mtx_push(&sp->ms);
    mtx_rot_y(&sp->ms, w0_s16(obj, TURN));
    for (int i = 0; i < 3; i++) {
        if (i)
            mtx_rot_y(&sp->ms, THIRD_OF_TURN);
        if (b->work0[PETALS] & (4 >> i))
            draw_capture_part(sp, i);
    }
    mtx_pop(&sp->ms);
    for (int i = 3; i < 7; i++) {
        mtx_push(&sp->ms);
        if (i == 5)
            mtx_rot_y(&sp->ms, w0_s16(obj, TURN));
        draw_capture_part(sp, i);
        mtx_pop(&sp->ms);
    }
    mtx_pop(&sp->ms);
}

/* ---- Petals ---- */

/* 0x0603F9E4: a petal the Capture lost: for a second it flies out, turning, and falls.
 * work0+0 is how far out it is. */
static void petal_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    int left = w0_s16(obj, TIMER) - 1;
    if (left == 0) {
        obj_free(sys, obj);
        return;
    }
    w0_set16(obj, TIMER, (int16_t)left);
    b->rot_y = (int16_t)(b->rot_y - 0xAA);
    b->rot_z = (int16_t)(b->rot_z - 0x400);
    b->vy += 0x3000;
    b->y += b->vy;
    w0_set32(obj, 0, w0_s32(obj, 0) + 0x28000);
    if (!stage_drawing(sp))
        return;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_rot_y(&sp->ms, b->rot_y);
    mtx_translate(&sp->ms, w0_s32(obj, 0), 0, 0);
    mtx_translate(&sp->ms, 64 << 16, 0, 0);
    mtx_rot_z(&sp->ms, b->rot_z);
    mtx_translate(&sp->ms, -(64 << 16), 0, 0);
    draw_capture_part(sp, 0);
    mtx_pop(&sp->ms);
}

/* func_0603F982 */
static void drop_petal(struct stage_play *sp, const struct obj_node *cap, int16_t turn)
{
    struct obj_node *n = stage_spawn(sp, OBJ_LIST_EFFECT, petal_handler, 0x0603F9E4u);
    if (!n)
        return;
    n->b.x = cap->b.x;
    n->b.y = cap->b.y - (152 << 16) + (w0_s32(cap, BOB) >> 2);
    n->b.z = cap->b.z;
    n->b.rot_y = (int16_t)(cap->b.rot_y + w0_s16(cap, TURN) + turn);
    n->b.vy = -(4 << 16);
    n->b.gouraud = cap->b.gouraud;
    w0_set16(n, TIMER, 60);
}

/* ---- Its colours, petals and size: func_0603FB00, every tick ---- */

/* What it has at so many chips still to come. */
static int by_chips(int needed, const uint8_t (*table)[2])
{
    while (needed < (*table)[0])
        table++;
    return (*table)[1];
}

static uint16_t whiter(uint16_t colour, int white)
{
    unsigned out = 0x8000;
    for (int shift = 0; shift < 15; shift += 5) {
        int c = colour >> shift & 31;
        out |= (unsigned)(c + ((31 - c) * white >> 8)) << shift;
    }
    return (uint16_t)out;
}

static void set_colours(struct stage_play *sp, const struct obj_node *obj)
{
    static const uint32_t by_mare[4] = { 0x06093E38, 0x06093E78, 0x06093E58, 0x06093E98 };
    /* 16 steps of 16 colours each; the first stage has none. */
    static const uint32_t pulse[4] = { 0, 0x06093838, 0x06093A38, 0x06093C38 };
    const uint8_t *base = gmem_at(&sp->mem, by_mare[sp->mare & 3], 32);
    unsigned stage = obj->b.anim_index & 3u, step = sp->gs.tick_count >> 1 & 15;
    const uint8_t *over = pulse[stage] ? gmem_at(&sp->mem, pulse[stage] + 32 * step, 32) : NULL;
    if (!base)
        return;
    /* Just some of them, but in the last stage's brightest steps all. */
    unsigned which = !over ? 0 : stage == 3 && (step == 5 || step == 10 || step == 12) ? 0xFFFF : 0x0878;
    uint16_t colours[16];
    for (int i = 0; i < 16; i++)
        colours[i] = whiter(be16((which >> i & 1 ? over : base) + 2 * i), obj->b.work0[WHITE]);
    tex_set_palette(&sp->tex, PALETTE_ID, colours);
}

/* Its scale swings to 1, twice as fast on the way out. */
static void spring_scale(struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    int32_t scale = w0_s32(obj, SCALE), speed = (int32_t)((uint32_t)(uint16_t)b->work16 << 16 | b->color);
    int32_t pull = scale >= ONE ? -0x1A0 : 0x1A0;
    if (scale != ONE || speed) {
        if (scale >= ONE ? speed > 0 : speed < 0) {
            speed += 2 * pull;
            scale += speed;
            if ((pull < 0) != (scale >= ONE)) {
                speed = 0;
                scale = ONE;
            }
        } else {
            speed += pull;
            scale += speed;
        }
    }
    speed = speed >= 0xA00 ? 0xA00 : speed < -0xA00 ? -0xA00 : speed;
    w0_set32(obj, SCALE, scale);
    b->work16 = (int16_t)(speed >> 16);
    b->color = (uint16_t)speed;
}

static void capture_finish(struct stage_play *sp, struct obj_node *obj)
{
    static const uint8_t petals[4][2] = { { 16, 7 }, { 11, 3 }, { 6, 1 }, { 0, 0 } };      /* D_0603FAB0 */
    static const uint8_t colours[4][2] = { { 16, 0 }, { 11, 1 }, { 6, 2 }, { 0, 3 } };     /* D_0603FAB8 */
    struct obj_body *b = &obj->b;
    b->work0[WHITE] = b->work0[WHITE] > 16 ? (uint8_t)(b->work0[WHITE] - 16) : 0;
    set_colours(sp, obj);
    int have = by_chips(sp->chips_needed, petals), lost = have ^ b->work0[PETALS];
    b->work0[PETALS] = (uint8_t)have;
    for (int i = 0; i < 3; i++)
        if (lost & (4 >> i))
            drop_petal(sp, obj, (int16_t)(i * THIRD_OF_TURN));
    int stage = by_chips(sp->chips_needed, colours);
    if (stage != b->anim_index && !(sp->gs.tick_count >> 1 & 15))
        b->anim_index = (uint8_t)stage;
    w0_set16(obj, TURN, (int16_t)(w0_s16(obj, TURN) - 0xAA));
    spring_scale(obj);
    if (stage_drawing(sp))
        capture_draw(sp, obj);
}

/* ---- The chips it takes ---- */

#define CHIPS           96
#define CHIP_ORBIT_GFX  0x06013FCEu
#define CHIP_SPIN       0x06014076u
#define CHIP_GOES_GFX   0x06013AAEu

/* Fields: work0+0 its last script; +8 a timer; +13 whether it shows before
 * then; rot_y and rot_z where it is around the player, and course_pos how far. */
#define SHOWN 13

static void chip_place(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    int32_t s, c;
    math_sincos_fx(b->rot_z, &s, &c);
    int32_t out = math_fxmul(c, b->course_pos), up = math_fxmul(s, b->course_pos);
    math_sincos_fx(b->rot_y, &s, &c);
    b->x = pl->x + math_fxmul(c, out);
    b->y = pl->y - up;
    b->z = pl->z + math_fxmul(s, out);
}

static void chip_draw(struct stage_play *sp, struct obj_node *obj, int scale)
{
    if (!stage_drawing(sp))
        return;
    int16_t was = obj->b.rot_x;
    obj->b.rot_x = (int16_t)scale;
    stage_draw_billboard(sp, &obj->b);
    obj->b.rot_x = was;
}

/* 0x0603FF66: goes on out, ever slower, for 12 ticks. */
static void chip_goes_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct obj_body *b = &obj->b;
    int left = w0_s16(obj, TIMER) - 1;
    if (left < 0) {
        obj_free(sys, obj);
        return;
    }
    w0_set16(obj, TIMER, (int16_t)left);
    b->course_pos += b->vx;
    b->vx -= 0x1000;
    chip_place(user, obj);
    spr_anim_step(user, obj, be32(b->work0));
    chip_draw(user, obj, b->rot_x);
}

/* 0x0603FEA4: winds out from the player for 8 to 135 ticks. */
static void chip_orbit_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct obj_body *b = &obj->b;
    int left = w0_s16(obj, TIMER) - 1;
    if (left < 0) {
        b->gfx = CHIP_GOES_GFX;
        b->vx = 4 << 16;
        b->anim_index = 0;
        left = 12;
        obj->handler = chip_goes_handler;
        obj->handler_id = 0x0603FF66u;
    }
    w0_set16(obj, TIMER, (int16_t)left);
    b->rot_z = (int16_t)(b->rot_z + 0x111);
    b->rot_x = (int16_t)(b->rot_x + 12 >= 0x180 ? 0x180 : b->rot_x + 12);
    b->course_pos += 0x18000;
    chip_place(user, obj);
    if (b->work0[SHOWN]) {
        spr_anim_step(user, obj, CHIP_SPIN);
        chip_draw(user, obj, 0xA0);
    }
}

/* 0x0603FE70 */
static void chip_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    w0_set16(obj, TIMER, (int16_t)((stage_math_rand(user) & 0x7F) + 8));
    obj->b.course_pos = 0;
    obj->b.gfx = CHIP_ORBIT_GFX;
    obj->handler = chip_orbit_handler;
    obj->handler_id = 0x0603FEA4u;
}

/* func_0603FDE0: always 96 of them, though only as many show as it takes. */
static void spawn_chips(struct stage_play *sp)
{
    static const uint32_t scripts[8] = {      /* D_0603FE50 */
        0x06013D1E, 0x06013D38, 0x06013D52, 0x06013D6C, 0x06013D86, 0x06013D1E, 0x06013D38, 0x06013D52,
    };
    int taken = sp->chips_needed >= sp->chips_held ? sp->chips_held : sp->chips_needed;
    for (int i = CHIPS; i > 0; i--) {
        struct obj_node *n = stage_spawn(sp, OBJ_LIST_EFFECT, chip_init_handler, 0x0603FE70u);
        int16_t yaw = (int16_t)stage_math_rand(sp), roll = (int16_t)stage_math_rand(sp);
        if (!n)
            continue;
        n->b.rot_y = yaw;
        n->b.rot_z = roll;
        w0_set32(n, 0, (int32_t)scripts[i & 7]);
        n->b.work0[SHOWN] = i < taken ? 0xFF : 0;
    }
}

/* ---- Taking them ---- */

/* 0x0603F898: the Capture flashes and sounds as the chips reach it. work64 is its
 * place in the pool. */
static void flash_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)user;
    int t = w0_s16(obj, TIMER) + 1;
    if (t == 5 || t == 46 || t == 30) {
        sys->pool[obj->b.work64].b.work0[WHITE] = 0xFF;
        sfx_play(3, 1, t == 30 ? 33 : 34);      /* 0x0603F8D0, 0x0603F900 */
    }
    w0_set16(obj, TIMER, (int16_t)t);
    if (t == 48)
        obj_free(sys, obj);
}

/* 0x0603F926: the sound of its going, twice. */
static void gone_sound_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)user;
    int t = w0_s16(obj, TIMER) + 1;
    if (t == 1 || t == 10)
        sfx_play(4, 1, 55);                     /* 0x0603F93E, 0x0603F960 */
    w0_set16(obj, TIMER, (int16_t)t);
    if (t == 10)
        obj_free(sys, obj);
}

static void idle_handler(struct obj_sys *sys, struct obj_node *obj, void *user);

/* 0x0603F714: broken, it falls over and shrinks away. */
static void break_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    b->rot_z = (int16_t)(b->rot_z + 0x16C);
    int32_t ceiling, floor;
    ground_height(&sp->ground, b->x, b->z, b->y, &ceiling, &floor);
    b->vy += 0x3000;
    b->y += b->vy;
    if (b->y >= floor) {
        b->y = floor;
        b->vy = -b->vy >> 1;
    }
    w0_set16(obj, TURN, (int16_t)(w0_s16(obj, TURN) - 0x400));
    int32_t scale = w0_s32(obj, SCALE) - 0x38E;
    w0_set32(obj, SCALE, scale < 0 ? 0 : scale);
    b->work16 = 0;
    b->color = 0;
    step_poses(sp, obj, POSES_TAKE, 0x18000, 2);
    int left = w0_s16(obj, TIMER) - 1;
    if (left < 0) {
        /* Also flashes the screen (0x0603D82C). */
        sp->cam.ctrl_flags &= ~1u;
        if (sp->pl_obj->b.work0[6] == 0u)
            sp->cam_dist_ease = 1;
        stage_spawn(sp, OBJ_LIST_EFFECT, gone_sound_handler, 0x0603F926u);
        sp->nightmaren.mgr_mask = 2u;
        sp->nightmaren.mgr_cmd = 6;
        obj_free(sys, obj);
        return;
    }
    w0_set16(obj, TIMER, (int16_t)left);
    capture_finish(sp, obj);
}

/* 0x0603F5CC: takes the chips, the player held at it. */
static void take_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    step_poses(sp, obj, POSES_TAKE, 0x14000, 2);
    int left = w0_s16(obj, TIMER) - 1, pull = left >= 0x70;
    if (left < 0) {
        /* It pulls the player once more here: the test on the time left gets
         * the new handler's address, still in r0. */
        pull = 1;
        sp->cam.ctrl_flags &= ~1u;
        b->gfx = 0;
        obj->handler = idle_handler;
        obj->handler_id = 0x0603F238u;
    }
    w0_set16(obj, TIMER, (int16_t)left);
    if (pull) {
        struct obj_body *pl = &sp->pl_obj->b;
        pl->course_pos += b->vx;
        pl->x += b->vx;
        pl->y += b->vy;
        pl->z += b->vz;
    }
    if (left == 108) {
        int needed = sp->chips_needed - sp->chips_held;
        sp->chips_held = (uint8_t)(needed > 0 ? 0 : -needed);
        sp->chips_needed = needed > 0 ? needed : 0;
        if (needed <= 0) {
            live_event(sp, LIVE_BREAK, b);
            sfx_play(4, 1, 32);                 /* 0x0603F6B6 */
            sp->dualized = 1;
            sp->score.event |= MARE_CAPTURE_BROKEN;
            b->vy = -(4 << 16);
            obj->handler = break_handler;
            obj->handler_id = 0x0603F714u;
        }
    }
    capture_finish(sp, obj);
}

/* ---- Waiting ---- */

static void tell_nightmaren(struct stage_play *sp, const struct obj_body *b)
{
    sp->nightmaren.target_x = b->x;
    sp->nightmaren.target_y = b->y - (80 << 16);
    sp->nightmaren.target_z = b->z;
}

/* Where it hangs: just over the ground for a child, or where it was placed; for
 * NiGHTS within 256 units, level with it. */
static void follow_player(struct stage_play *sp, struct obj_body *b)
{
    const struct obj_body *pl = &sp->pl_obj->b;
    int child = pl->work0[6] != 0;
    int32_t ceiling, floor, y;
    if (!child && b->work64 < 0) {
        y = -b->work64;
    } else if (!child && stage_obj_near_player_2d(sp, b->x, b->z, 256 << 16) >= 0) {
        return;
    } else {
        ground_height(&sp->ground, b->x, b->z, b->y, &ceiling, &floor);
        y = floor - (48 << 16);
        if (!child) {
            int32_t level = pl->y + (196 << 16), top = ceiling + (272 << 16);
            level = level < top ? top : level;
            y = level >= y ? y : level;
        }
    }
    b->y = step_toward(b->y, y, 0x38000);
}

/* 0x0603F238 */
static void idle_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    if (sp->dualized == 1) {
        obj_free(sys, obj);
        return;
    }
    tell_nightmaren(sp, b);
    follow_player(sp, b);
    if (stage_obj_near_player_2d(sp, b->x, b->z, 768 << 16) < 0 &&
        !near_2d(sp->cam.x - b->x, sp->cam.z - b->z, 768 * 768))
        return;
    step_poses(sp, obj, POSES_IDLE, 0x18000, 2);
    int child = pl->work0[6] != 0;
    if (!sp->gs.freeze && !((uint32_t)pl->work64 >> 24) && sp->chips_held &&
        !stage_obj_near_player(sp, b->x, b->y - ABOVE, b->z, (child ? 96 : 64) << 16)) {
        struct obj_node *flash = stage_spawn(sp, OBJ_LIST_EFFECT, flash_handler, 0x0603F898u);
        if (flash)
            flash->b.work64 = (int32_t)(obj - sys->pool);
        player_capture_lock(sp);
        spawn_chips(sp);
        /* The player goes the rest of the way in 16 ticks. */
        if (child) {
            b->vx = (b->x - pl->x) >> 4;
            b->vz = (b->z - pl->z) >> 4;
        } else {
            b->vx = -(path_dist(&sp->path, b->course, b->course_pos, pl->course, pl->course_pos) >> 4);
            b->vz = 0;
            sp->cam.ctrl_flags |= 1u;
        }
        b->vy = (b->y - ABOVE - pl->y) >> 4;
        w0_set16(obj, TIMER, 0x80);
        sp->score.event |= MARE_CHIPS_GIVEN;
        obj->handler = take_handler;
        obj->handler_id = 0x0603F5CCu;
    }
    capture_finish(sp, obj);
}

/* ---- Coming ---- */

/* 0x0603F160: unfolds, growing from nothing. */
static void appear_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    if (step_poses(sp, obj, POSES_APPEAR, 0x8000, 0) == 4) {
        obj->b.gfx = 0;
        sp->gs.play_time = 0;
        obj->handler = idle_handler;
        obj->handler_id = 0x0603F238u;
    }
    capture_finish(sp, obj);
}

/* 0x0603F124 */
static void appear_wait_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    int left = w0_s16(obj, TIMER) - 1;
    if (left < 0) {
        sfx_play(1, 1, 3);                      /* 0x0603F13C */
        obj->handler = appear_handler;
        obj->handler_id = 0x0603F160u;
    }
    w0_set16(obj, TIMER, (int16_t)left);
}

/* func_0603E964 and 0x0603EF88. D_0603EB54[stage / 2] is a list of the four mares'
 * course positions and heights. */
int spawn_capture(struct stage_play *sp, unsigned mare, int at_once)
{
    const uint8_t *list = stage_mem(sp, 0x0603EB54u + (sp->gs.stage >> 1) * 4u, 4);
    const uint8_t *entry = list ? stage_mem(sp, be32(list) + mare * 4u, 4) : NULL;
    const uint8_t *rec = entry ? stage_mem(sp, be32(entry), 8) : NULL;
    struct obj_node *cap = rec ? stage_spawn(sp, OBJ_LIST_EFFECT, idle_handler, 0x0603F238u) : NULL;
    if (!cap)
        return 0;
    struct obj_body *b = &cap->b;
    b->course = (int8_t)rec[3];
    b->course_pos = (int32_t)be32(rec);
    b->work64 = (int32_t)be32(rec + 4);
    b->gouraud = SHADING;
    b->work0[PETALS] = 7;
    path_place_obj(&sp->path, cap);
    int32_t ceiling, floor;
    b->y = b->work64 < 0 ? -b->work64 : b->work64;
    if (sp->gs.stage == 4 && mare == 3) {       /* off the course */
        b->x = 0x1F30 << 16;
        b->y = 0x0860 << 16;
        b->z = 0x10F0 << 16;
    }
    if (mare == 0) {
        ground_height(&sp->ground, b->x, b->z, b->y, &ceiling, &floor);
        b->y = floor - (48 << 16);
    }
    tell_nightmaren(sp, b);
    if (at_once) {
        w0_set32(cap, SCALE, ONE);
        sp->capture_pose.poses = POSES_IDLE;
        sp->capture_pose.at = 0;
        sp->gs.play_time = 0;
    } else {
        w0_set16(cap, TIMER, 11);       /* 10, from the next tick */
        cap->handler = appear_wait_handler;
        cap->handler_id = 0x0603F124u;
    }
    sp->chips_needed = 20;
    return 1;
}
