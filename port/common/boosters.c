/* What sends NiGHTS dashing on: the boosters and the hoops of lights
 * (asm/game/060402F4.s, 06040554.s, 060440B8.s). */
#include "stage_internal.h"

#include "be.h"
#include "sfx.h"

#define UNIT 0x10000

/* ---- Boosters (0x0604053C, 0x06040648) ----
 * They share one model, whose shape one object moves; touching any starts it again. */

#define BOOSTER_MODEL   0x06082A64u
#define BOOSTER_POSES   0x06040788u
#define BOOSTER_POINTS  61          /* and its radius */

/* 0x060404CE, on the effect list */
static void booster_shape_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    const uint8_t *pose = stage_mem(sp, BOOSTER_POSES + 4 + 8 * (obj->b.gfx >> 16), 8);
    if (pose)
        obj->b.gfx += be32(pose + 4);
    if (sp->gs.draw_pass && !(sp->gs.tick_count >> 1 & 1)) {
        sp->booster.shape = (int32_t)obj->b.gfx;
        sp->booster.shaped = 1;
    }
}

void booster_init(struct stage_play *sp)
{
    sp->booster.obj = stage_spawn(sp, OBJ_LIST_EFFECT, booster_shape_handler, 0x060404CEu);
}

static void booster_draw(struct stage_play *sp, const struct obj_node *obj, int16_t turn)
{
    const struct obj_body *b = &obj->b;
    uint8_t buf[BOOSTER_POINTS * 12];
    if (!stage_drawing(sp))
        return;
    int32_t scale = w0_s16(obj, 4) * 256;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_scale(&sp->ms, scale, scale, scale);
    mtx_rot_y(&sp->ms, b->rot_y + 0x4000);
    mtx_rot_x(&sp->ms, b->rot_z - 0x4000);
    if (turn)
        mtx_rot_z(&sp->ms, turn);
    if (sp->booster.shaped)
        stage_draw_model_posed(sp, BOOSTER_MODEL, w0_s16(obj, 4), b->gouraud,
                               stage_morph_points(sp, BOOSTER_POSES, sp->booster.shape, 0, BOOSTER_POINTS, buf));
    else
        stage_draw_model(sp, BOOSTER_MODEL, w0_s16(obj, 4), b->gouraud);
    mtx_pop(&sp->ms);
}

/* func_0603E528, on the effect list: the camera swings in and out while the player is
 * put on another course. */
static void camera_swing_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    b->rot_y = (int16_t)(b->rot_y + 8 > 0x200 ? 0x200 : b->rot_y + 8);
    b->rot_x = (int16_t)(b->rot_x + 0x200);
    int32_t s, c;
    math_sincos((uint16_t)b->rot_x, &s, &c);
    sp->cam.dist = (int16_t)(0x100 - (s >> 7));
    if (b->rot_x < 0) {
        sp->cam.dist = 0x100;
        obj_free(sys, obj);
    }
}

static int booster_touched(struct stage_play *sp, const struct obj_node *obj)
{
    const struct obj_body *b = &obj->b;
    if (sp->gs.freeze || stage_obj_near_player(sp, b->x, b->y, b->z, 40 << 16) < 0)
        return 0;
    live_event(sp, LIVE_BOOST, b);
    player_dash_launch(&sp->pl, sp->pl_obj, obj, 4 * UNIT);
    return 1;
}

static void booster_restart(struct stage_play *sp)
{
    sfx_play(3, 1, 27);     /* 0x06040598, 0x060406BE */
    if (sp->booster.obj)
        sp->booster.obj->b.gfx = 0;
}

/* 0x0604053C */
static void booster_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    int busy = (uint32_t)sp->pl_obj->b.work64 >> 24;
    if (!busy && booster_touched(sp, obj))
        booster_restart(sp);
    booster_draw(sp, obj, 0);
}

/* 0x06040648: sends the player to its own place on the course too, if that is far. */
static void course_booster_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    if (booster_touched(sp, obj)) {
        struct obj_body *pl = &sp->pl_obj->b;
        int32_t d = path_dist(&sp->path, obj->b.course, obj->b.course_pos, pl->course, pl->course_pos);
        if (d >= 64 * UNIT || d <= -64 * UNIT) {
            pl->course_pos = obj->b.course_pos;
            stage_spawn(sp, OBJ_LIST_EFFECT, camera_swing_handler, 0x0603E528u);
        }
        booster_restart(sp);
    }
    booster_draw(sp, obj, obj->b.rot_x);
}

/* ---- Hoops of lights (0x060440B8) ----
 * Flying through gives a bar of dash; then it closes in, and hurts who it catches. */

#define HOOP_RADIUS     0       /* 16.16 */
#define HOOP_SCALE      4       /* 8.8 */
#define HOOP_SPIN       6
#define HOOP_TICKS      8
#define HOOP_FRAMES     0x06014CFAu
#define HOOP_POINTS     0x06080350u
#define HOOP_LIGHTS     16

static void hoop_draw(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    if (!sp->gs.draw_pass) {
        w0_set16(obj, HOOP_SPIN, (int16_t)(w0_s16(obj, HOOP_SPIN) + 0x200));
        return;
    }
    const uint8_t *points = gmem_at(&sp->mem, HOOP_POINTS, HOOP_LIGHTS * 24);
    if (!stage_drawing(sp) || !points)
        return;
    int32_t scale = w0_s16(obj, HOOP_SCALE) * 256;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_rot_y(&sp->ms, b->rot_y);
    mtx_rot_z(&sp->ms, b->rot_z);
    mtx_rot_x(&sp->ms, b->rot_x);
    mtx_scale(&sp->ms, scale, scale, scale);
    int16_t roll = b->rot_z;
    b->rot_z = w0_s16(obj, HOOP_SPIN);      /* the lights' own turn */
    for (int i = 0; i < HOOP_LIGHTS; i++, points += 24) {   /* every other point */
        mtx_push(&sp->ms);
        mtx_translate(&sp->ms, (int32_t)be32(points), (int32_t)be32(points + 4), (int32_t)be32(points + 8));
        stage_draw_billboard_unscaled(sp, b);
        mtx_pop(&sp->ms);
    }
    b->rot_z = roll;
    mtx_pop(&sp->ms);
}

static void hoop_shrink(struct obj_node *obj)
{
    w0_set16(obj, HOOP_SCALE, (int16_t)(w0_s16(obj, HOOP_SCALE) - 16));
}

/* 0x06044354 */
static void hoop_gone_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    int left = w0_s16(obj, HOOP_TICKS) - 1;
    if (!left) {
        stage_mark_collected(sp, obj);
        obj_free(sys, obj);
        return;
    }
    w0_set16(obj, HOOP_TICKS, (int16_t)left);
    hoop_shrink(obj);
    hoop_draw(sp, obj);
}

/* 0x06044300: the child is thrown back. */
static void hoop_throw_child(struct stage_play *sp)
{
    struct player_state *ps = &sp->pl;
    sfx_play(1, 2, 1);      /* 0x06044300 */
    ps->anim.motion_req = 0xAE;
    ps->anim.motion_cur = 0;
    ps->motion_wait = 0x9E;
    ps->flags = PLAYER_INPUT_LOCK;
    ps->held = 0;
    ps->trig = 0;
    ps->action = -127;
    ps->thrust = -ps->thrust;
    sp->pl_obj->b.vy = -4 * UNIT;
}

/* 0x0604423E: closing in. */
static void hoop_closing_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    int left = w0_s16(obj, HOOP_TICKS) - 1;
    if (!left) {
        obj->handler = hoop_gone_handler;
        obj->handler_id = 0x06044354u;
        left = 44;
    }
    w0_set16(obj, HOOP_TICKS, (int16_t)left);
    hoop_shrink(obj);
    int32_t scale = w0_s16(obj, HOOP_SCALE) * 256;
    if (stage_obj_near_player(sp, b->x, b->y, b->z, math_fxmul(scale, 80 * UNIT)) < 0) {
        int32_t x = pl->x, y = pl->y, z = pl->z;
        int r = solid_collide(sp, obj, 0x0604437Cu, scale, b->x, b->y, b->z, 0,
                              b->rot_y, (int16_t)(b->rot_z + 0x4000), NULL);
        pl->x = x;
        pl->y = y;
        pl->z = z;
        if (r == 0) {
            w0_set16(obj, HOOP_TICKS, (int16_t)(left + 44));
            obj->handler = hoop_gone_handler;
            obj->handler_id = 0x06044354u;
            if (pl->work0[6])
                hoop_throw_child(sp);
            else
                player_be_hurt(sp);
        }
    }
    hoop_draw(sp, obj);
}

/* 0x060440EC */
static void hoop_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    const struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    if (!sp->gs.freeze && stage_obj_near_player(sp, b->x, b->y, b->z, w0_s32(obj, HOOP_RADIUS)) >= 0 &&
        stage_crossed_plane(sp, b, w0_s16(obj, HOOP_SCALE) * 256, b->rot_y, b->rot_z, NULL)) {
        score_link(sp, 10, 1);
        sfx_play(5, 1, 17);     /* 0x0604414A */
        sp->dash_stock = sp->dash_stock >= 126 ? 127 : (uint8_t)(sp->dash_stock + 1);
        w0_set16(obj, HOOP_TICKS, 16);
        obj->handler = hoop_closing_handler;
        obj->handler_id = 0x0604423Eu;
    }
    hoop_draw(sp, obj);
}

/* 0x060440B8 */
static void hoop_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    w0_set16(obj, HOOP_SPIN, 0);
    w0_set32(obj, HOOP_RADIUS, math_fxmul(w0_s16(obj, HOOP_SCALE) * 256, 80 * UNIT));
    w0_set16(obj, 10, 0x100);
    obj->b.gfx = HOOP_FRAMES;
    obj->handler = hoop_handler;
    obj->handler_id = 0x060440ECu;
}

int booster_bind(struct obj_node *obj)
{
    switch (obj->handler_id) {
    case 0x0604053Cu: obj->handler = booster_handler; return 1;
    case 0x06040648u: obj->handler = course_booster_handler; return 1;
    case 0x060440B8u: obj->handler = hoop_init_handler; return 1;
    }
    return 0;
}
