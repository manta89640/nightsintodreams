/* Rings, star rings and acrobat rings, and the sparks of a star ring
 * (asm/game/060400E4.s, 060407B4.s). */
#include "stage_internal.h"

#include "be.h"
#include "sfx.h"
#include "sprite.h"

#define RING_MODEL      0x060806D0u
#define ACROBAT_MODEL   0x06080330u
#define STAR_MODELS     0x06082154u   /* both halves, the 2nd gone, the 1st gone, both gone */
#define STAR_SHADING    0x1B04
#define DASH_STOCK_MAX  100

/* The fields: work0[0] the halves of a star ring still there; +2 on Soft
 * Museum, which side of the wall it is on; +4 the scale, 8.8; +8 a timer. */
#define HALVES  0
#define SIDES   2
#define SCALE   4
#define TIMER   8
#define COLLAPSE_TICKS 60

static int32_t ring_scale(const struct obj_node *obj)
{
    return (int32_t)w0_s16(obj, SCALE) * 256;
}

/* func_060175BE: has the player crossed the ring's plane since the last tick? It
 * lies across the local x axis, turned by yaw and roll. lim holds what must hold
 * of the player's place on it, in units of the scale: z >= lim[0], y >= lim[1],
 * z <= lim[2], y <= lim[3]; NULL takes the whole plane. */
static int crossed_plane(const struct stage_play *sp, const struct obj_body *b, int32_t scale,
                         int16_t yaw, int16_t roll, const int16_t lim[4])
{
    const struct obj_body *pl = &sp->pl_obj->b;
    const struct trail_point *was = &sp->trail[((sp->trail_head - 16u) & 0x0FF0u) >> 4];
    int32_t x0 = was->x - b->x, y0 = was->y - b->y, z0 = was->z - b->z;
    int32_t x1 = pl->x - b->x, y1 = pl->y - b->y, z1 = pl->z - b->z;
    int32_t s, c;
    math_sincos_fx(yaw, &s, &c);
    x0 = math_fxmul(c, x0) - math_fxmul(s, z0);
    int32_t x = math_fxmul(c, x1) - math_fxmul(s, z1);
    z1 = math_fxmul(c, z1) + math_fxmul(s, x1);
    math_sincos_fx(roll, &s, &c);
    x0 = math_fxmul(c, x0) + math_fxmul(s, y0);
    x1 = math_fxmul(c, x) + math_fxmul(s, y1);
    y1 = math_fxmul(c, y1) - math_fxmul(s, x);
    if ((x0 ^ x1) >= 0)
        return 0;
    return !lim || (z1 >= lim[0] * scale && y1 >= lim[1] * scale && z1 <= lim[2] * scale && y1 <= lim[3] * scale);
}

static int player_near(const struct stage_play *sp, const struct obj_node *obj, int radius)
{
    const struct obj_body *b = &obj->b;
    return stage_obj_near_player(sp, b->x, b->y, b->z, radius * ring_scale(obj)) >= 0;
}

static void fill_dash(struct stage_play *sp, int bars)
{
    int stock = sp->dash_stock + bars;
    sp->dash_stock = (uint8_t)(stock >= DASH_STOCK_MAX ? DASH_STOCK_MAX : stock);
}

/* Soft Museum's rings can stand on a wall's near side, its far side (128 units
 * on) or both. Others are on the near side. */
static int on_side(const struct stage_play *sp, const struct obj_node *obj, int far)
{
    if (sp->gs.stage != 8)
        return !far;
    int sides = w0_s16(obj, SIDES) >> 4;
    return sides != !far;
}

/* ---- Rings ---- */

/* 0x06040388 and 0x060401D8 */
static void ring_draw(struct stage_play *sp, struct obj_node *obj, uint32_t model, int bonus_spin)
{
    struct obj_body *b = &obj->b;
    if (!sp->gs.draw_pass)
        return;
    if (sp->score.bonus_time)
        b->rot_x = (int16_t)(b->rot_x + bonus_spin);
    if (!stage_drawing(sp))
        return;
    int32_t scale = ring_scale(obj);
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_scale(&sp->ms, scale, scale, scale);
    mtx_rot_y(&sp->ms, b->rot_y);
    mtx_rot_z(&sp->ms, b->rot_z);
    for (int far = 0; far < 2; far++) {
        if (!on_side(sp, obj, far))
            continue;
        mtx_push(&sp->ms);
        if (far)
            mtx_translate(&sp->ms, 0, 0, 128 << 16);
        mtx_rot_x(&sp->ms, b->rot_x);
        stage_draw_model(sp, model, scale >> 8, b->gouraud);
        mtx_pop(&sp->ms);
    }
    mtx_pop(&sp->ms);
}

/* The last second of a ring: frees it at the end. */
static int collapsing(struct obj_sys *sys, struct obj_node *obj, int grow)
{
    int left = w0_s16(obj, TIMER) - 1;
    if (left == 0) {
        obj_free(sys, obj);
        return 0;
    }
    w0_set16(obj, TIMER, (int16_t)left);
    w0_set16(obj, SCALE, (int16_t)(w0_s16(obj, SCALE) + grow));
    return 1;
}

/* 0x060404B0 */
static void ring_collapse_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    if (collapsing(sys, obj, -16))
        ring_draw(user, obj, RING_MODEL, 0x100);
}

/* 0x060402DA */
static void ring_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    const struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    if (!sp->gs.freeze && player_near(sp, obj, 80) &&
        crossed_plane(sp, b, ring_scale(obj), b->rot_y, b->rot_z, NULL)) {
        sp->live.rings++;
        score_link(sp, 10, 1);
        sfx_play(5, 1, 17);                 /* 0x06040354 */
        fill_dash(sp, 1);
        w0_set16(obj, TIMER, COLLAPSE_TICKS);
        stage_mark_collected(sp, obj);
        obj->handler = ring_collapse_handler;
        obj->handler_id = 0x060404B0u;
    }
    ring_draw(sp, obj, RING_MODEL, 0x100);
}

/* ---- Acrobat rings ---- */

/* 0x06040280 */
static void acrobat_collapse_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (w0_s16(obj, TIMER) == 1)
        stage_mark_collected(sp, obj);
    if (collapsing(sys, obj, -16))
        ring_draw(sp, obj, ACROBAT_MODEL, -0x200);
}

/* 0x060400E4 */
static void acrobat_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    if (!sp->gs.freeze) {
        b->rot_x += 0x80;
        if (player_near(sp, obj, 80) &&
            crossed_plane(sp, b, ring_scale(obj), b->rot_y, b->rot_z, NULL)) {
            /* Also changes the music and clears the ribbon's points (D_060F6DF8). */
            if (sp->pl_obj->b.work0[6] == 0)
                sp->live.acrobat_ticks = 480;       /* D_060FFE70 */
            sp->live.tricks = 0;
            w0_set16(obj, TIMER, COLLAPSE_TICKS);
            obj->handler = acrobat_collapse_handler;
            obj->handler_id = 0x06040280u;
        }
    }
    ring_draw(sp, obj, ACROBAT_MODEL, -0x200);
}

/* ---- Star rings ---- */

#define SPARKS          17
#define SPARK_GFX       0x06014176u
#define SPARK_TWINKLE   0x0601421Eu   /* script while it hangs there */
#define SPARK_FALL      0x06014238u   /* and as it falls */
#define SPARK_FALL_AT   11

/* 0x06040CCC: hangs where the half ring was for 1 to 17 ticks, then drops,
 * bouncing off the ground and the ceiling. */
static void spark_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    int left = w0_s16(obj, TIMER) - 1;
    if (left == 0) {
        obj_free(sys, obj);
        return;
    }
    w0_set16(obj, TIMER, (int16_t)left);
    if (left <= SPARK_FALL_AT) {
        if (left == SPARK_FALL_AT) {
            b->frame = 0;
            b->anim_index = b->anim_timer = 0;
        }
        b->x += b->vx;
        b->y += b->vy;
        b->z += b->vz;
        b->vy += 0x3000;
        int32_t ceiling, floor;
        ground_height(&sp->ground, b->x, b->z, b->y, &ceiling, &floor);
        if (b->y < ceiling + (16 << 16)) {
            b->y = ceiling + (16 << 16);
            b->vy = -(b->vy >> 1);
        }
        if (b->y > floor - (16 << 16)) {
            b->y = floor - (16 << 16);
            b->vy = -(b->vy >> 1);
        }
    }
    spr_anim_step(sp, obj, left <= SPARK_FALL_AT ? SPARK_FALL : SPARK_TWINKLE);
    if (!stage_drawing(sp))
        return;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    stage_draw_billboard_unscaled(sp, b);
    mtx_pop(&sp->ms);
}

/* func_06040AFC: a spark for each of the 17 points of a half ring, thrown on
 * the way the player is going. */
static void spawn_sparks(struct stage_play *sp, const struct obj_node *obj, uint32_t points)
{
    const struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    const uint8_t *raw = gmem_at(&sp->mem, points, SPARKS * 12);
    if (!raw)
        return;
    struct vec3 p[SPARKS];
    for (int i = 0; i < SPARKS; i++, raw += 12)
        p[i] = (struct vec3){ (int32_t)be32(raw), (int32_t)be32(raw + 4), (int32_t)be32(raw + 8) };
    int32_t scale = ring_scale(obj);
    mtx_push_identity(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_scale(&sp->ms, scale, scale, scale);
    mtx_rot_y(&sp->ms, b->rot_y);
    mtx_rot_z(&sp->ms, b->rot_z);
    mtx_rot_x(&sp->ms, b->rot_x);
    mtx_transform_points(&sp->ms, p, p, SPARKS);
    mtx_pop(&sp->ms);
    int32_t s, c, speed = (pl->vx >> 1) + pl->vx;
    math_sincos_fx(pl->rot_y, &s, &c);
    for (int i = 0; i < SPARKS; i++) {
        struct obj_node *n = stage_spawn(sp, OBJ_LIST_STAGE, spark_handler, 0x06040CCCu);
        uint32_t up = stage_math_rand(sp) & 0x7FFFFu;
        if (!n)
            continue;
        n->b.gfx = SPARK_GFX;
        n->b.gouraud = STAR_SHADING;
        n->b.work16 = 0x100;
        n->b.x = p[i].x;
        n->b.y = p[i].y;
        n->b.z = p[i].z;
        n->b.vx = math_fxmul(c, speed);
        n->b.vy = -(int32_t)up;
        n->b.vz = -math_fxmul(s, speed);
        w0_set16(n, TIMER, (int16_t)(12 + SPARKS - i));
    }
}

/* 0x06040932. In bonus time the ring swells and shrinks (D_0603D2F8). */
static void star_ring_draw(struct stage_play *sp, const struct obj_node *obj)
{
    static const uint8_t gone[4] = { 3, 1, 2, 0 };
    const struct obj_body *b = &obj->b;
    if (!stage_drawing(sp))
        return;
    int32_t scale = ring_scale(obj);
    if (sp->score.bonus_time) {
        int32_t s, c;
        math_sincos((int16_t)(sp->gs.tick_count << 10), &s, &c);
        scale = math_fxmul(0x10000 + (s >> 2), scale);
    }
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_scale(&sp->ms, scale, scale, scale);
    mtx_rot_y(&sp->ms, b->rot_y);
    mtx_rot_z(&sp->ms, b->rot_z);
    mtx_rot_x(&sp->ms, b->rot_x);
    for (int far = 0; far < 2; far++) {
        if (!on_side(sp, obj, far))
            continue;
        if (far)
            mtx_translate(&sp->ms, 0, 0, 128 << 16);
        /* D_0603D6B8 could colour them by course: every course comes to the first. */
        stage_draw_model(sp, STAR_MODELS + gone[b->work0[HALVES] & 3] * 0x50u, scale >> 8, b->gouraud);
    }
    mtx_pop(&sp->ms);
}

/* 0x06040918 */
static void star_ring_burst_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    if (collapsing(sys, obj, 16))
        star_ring_draw(user, obj);
}

/* func_06040A90: the player through one half. turn is what that half is turned by. */
static int through_half(const struct stage_play *sp, const struct obj_node *obj, int16_t turn)
{
    static const int16_t flat[4] = { -120, -50, 0, 50 }, upright[4] = { -50, -120, 50, 0 };
    const struct obj_body *b = &obj->b;
    if (b->rot_x != 0)
        return crossed_plane(sp, b, ring_scale(obj), (int16_t)(b->rot_y - turn), 0, flat);
    return crossed_plane(sp, b, ring_scale(obj), b->rot_y, (int16_t)(b->rot_z + turn), upright);
}

/* 0x060407C8: each half is taken by itself, for two bars of dash. */
static void star_ring_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    static const struct { uint8_t bit; int16_t turn; uint32_t points; } halves[2] = {
        { 1, -0x4000, 0x060806F0u }, { 2, 0, 0x060807BCu },
    };
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
    if (!sp->gs.freeze) {
        b->gouraud = STAR_SHADING;
        if (player_near(sp, obj, 128)) {
            for (int i = 0; i < 2; i++) {
                if (!(b->work0[HALVES] & halves[i].bit) || !through_half(sp, obj, halves[i].turn))
                    continue;
                sp->live.rings++;
                fill_dash(sp, 2);
                score_link(sp, 10, 1);
                b->work0[HALVES] &= (uint8_t)~halves[i].bit;
                sfx_play(5, 1, 13);         /* 0x0604082E, 0x0604086C */
                spawn_sparks(sp, obj, halves[i].points);
            }
        }
        if (!b->work0[HALVES]) {
            w0_set16(obj, TIMER, COLLAPSE_TICKS);
            stage_mark_collected(sp, obj);
            obj->handler = star_ring_burst_handler;
            obj->handler_id = 0x06040918u;
            sfx_play(5, 1, 14);             /* 0x060408AC */
        }
    }
    star_ring_draw(sp, obj);
}

/* 0x060407B4 */
static void star_ring_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    obj->b.work0[HALVES] = 3;
    obj->handler = star_ring_handler;
    obj->handler_id = 0x060407C8u;
}

int ring_bind(struct obj_node *obj)
{
    switch (obj->handler_id) {
    case 0x060402DAu: obj->handler = ring_handler; return 1;
    case 0x060400E4u: obj->handler = acrobat_handler; return 1;
    case 0x060407B4u: obj->handler = star_ring_init_handler; return 1;
    default: return 0;
    }
}
