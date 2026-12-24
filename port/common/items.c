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

/* func_060429B4, func_06042CA0 */
static void item_credit(struct stage_play *sp, int star)
{
    score_link(sp, 10, 1);
    if (star) {
        if (sp->stars_held < 255u) sp->stars_held++;
        sfx_play(4, 1, 22);     /* 0x06042AD0, 0x06042BF0 */
    } else {
        if (sp->chips_held < 99u) sp->chips_held++;
        sfx_play(5, 1, 15);     /* 0x06042D0E, 0x06042974 */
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

/* func_060429E0, then 0x06042A90 or 0x06042CC8 */
void item_spawn_fly(struct stage_play *sp, struct obj_sys *sys, const struct obj_body *src)
{
    (void)sys;
    struct obj_node *n = stage_spawn(sp, OBJ_LIST_EFFECT, item_fly_handler, 0x06042D30u);
    if (!n)
        return;
    const struct obj_body *pl = &sp->pl_obj->b;
    struct obj_body *b = &n->b;
    int star = is_star(src);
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
    b->work64 = (int32_t)(stage_random(sp) & 0x1FFu) + 0x1FF;
    b->x = src->x;
    b->y = src->y;
    b->z = src->z;
    b->work68 = src->x - pl->x;
    b->work72 = src->y - pl->y;
    b->work76 = src->z - pl->z;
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

/* 0x06042868 and 0x06042B70. A paraloop round it, or the chip magnet, makes it fly to
 * the player; touching it takes it at once. */
void item_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj))
        return;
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
    }
    return 0;
}
