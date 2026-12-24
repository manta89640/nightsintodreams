/* The end of a night (asm/game/0602C534.s, 06034C4C.s): what happens when the time runs
 * out, and the alarm clock that comes for the child then. The clock is about from the end
 * of the opening on, over the child's head; while the child is NiGHTS it shrinks away. */
#include "stage_internal.h"

#include <string.h>

#include "be.h"
#include "sfx.h"

#define UNIT 65536

static int child_is_out(const struct stage_play *sp)
{
    return sp->pl_obj->b.work0[6] != 0;
}

/* ---- The alarm clock (func_06034C4C) ---- */

enum clock_state { CLOCK_ABOVE, CLOCK_SHRINKING, CLOCK_GROWING, CLOCK_CHASING, CLOCK_KNOCKED, CLOCK_CAUGHT };

/* The clock's fields: its tilt is rot_x, its heading rot_y, its size work72, its chase's
 * ticks work68, how long it still rests work64, its speed vx, and the floor it was last over
 * course_pos. */
#define CLOCK_WAIT    4     /* s16: ticks until it comes the first time */
#define CLOCK_ROCK    6     /* s16: how fast it tilts */
#define CLOCK_PUSH    9     /* s8: how much faster every tick */
#define CLOCK_HANDS   10    /* s16 */
#define CLOCK_STATE   12
#define CLOCK_MARE    0     /* +76 in the game: whether NiGHTS was out, as the clock last saw */
#define CLOCK_PACE    1     /* +78 in the game */

#define CLOCK_FIRST_WAIT 1200
#define CLOCK_REST       420
#define CLOCK_TEXTURE    0xD6u      /* its colours glow while it chases */
#define CLOCK_SHADING    0x67E00u   /* its Gouraud tables, and the beam's, in VDP1 VRAM */
#define CLOCK_SHADING_SIZE 0x1A0u
#define BEAM_SHADING     0x67FA0u
#define BEAM_SHADING_SIZE 0x60u

static void clock_rest(struct obj_node *clock)
{
    clock->b.work68 = 0;
    clock->b.work64 = CLOCK_REST;
    clock->b.work0[CLOCK_PACE] = 1;
}

static void copy_shading(struct stage_play *sp, uint32_t to, uint32_t from, uint32_t size)
{
    const uint8_t *src = gmem_at(&sp->mem, from, size);
    if (src && sp->tex.vram)
        memcpy(sp->tex.vram + to, src, size);
}

/* func_06035584: its light and colours, by how long it has been chasing. */
static void clock_glow(struct stage_play *sp, const struct obj_node *clock)
{
    unsigned t = (unsigned)clock->b.work68;
    unsigned step = (t >> 1) & 7;
    copy_shading(sp, CLOCK_SHADING, 0x06090658u + step * CLOCK_SHADING_SIZE, CLOCK_SHADING_SIZE);
    copy_shading(sp, BEAM_SHADING, 0x06091358u + step * BEAM_SHADING_SIZE, BEAM_SHADING_SIZE);
    const uint8_t *from = stage_mem(sp, 0x06035608u + (t & 30), 32);
    uint16_t colours[16];
    for (int i = 0; from && i < 16; i++)
        colours[i] = be16(from + 2 * i);
    if (from)
        tex_set_palette(&sp->tex, CLOCK_TEXTURE, colours);
}

/* func_06034E8C: it slows down when the child's chips change. */
static void clock_pace(struct stage_play *sp, struct obj_node *clock)
{
    uint8_t *pace = &clock->b.work0[CLOCK_PACE];
    if (sp->night.chips_seen != sp->chips_held && *pace)
        --*pace;
    sp->night.chips_seen = sp->chips_held;
}

/* func_06035108: thrown about, bouncing off the ground and the ceiling. */
static void clock_fly(struct stage_play *sp, struct obj_node *clock)
{
    struct obj_body *b = &clock->b;
    if (b->vy < 0)
        b->rot_x += 0x600;
    b->x += b->vx;
    b->y += b->vy;
    b->z += b->vz;
    b->vy += 0x4000;
    int32_t ceil, floor;
    ground_height(&sp->ground, b->x, b->z, b->y, &ceil, &floor);
    if (b->y > floor - 40 * UNIT || b->y < ceil + 40 * UNIT) {
        int down = b->y > floor - 40 * UNIT;
        b->vx >>= 1;
        b->vz >>= 1;
        if (down == (b->vy >> 1 > 0))
            b->vy = -(b->vy >> 1);
    }
}

static void spark_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (obj->handler_id == 0x06043A34u) {
        obj->b.rot_x = 0x180;
        obj->b.gfx = 0x060149FCu;
        w0_set16(obj, 0, 11);
        obj->b.frame = 0;
        obj->b.anim_index = obj->b.anim_timer = 0;
        obj->handler_id = 0x06043A58u;
        return;
    }
    if (stage_drawing(sp))
        stage_draw_billboard(sp, &obj->b);
    int16_t left = (int16_t)(w0_s16(obj, 0) - 1);
    if (!left) {
        obj_free(sys, obj);
        return;
    }
    w0_set16(obj, 0, left);
    spr_anim_step(sp, obj, 0x06014AA0u);
}

void spawn_hit_spark(struct stage_play *sp, enum obj_list_id list, int32_t x, int32_t y, int32_t z)
{
    struct obj_node *spark = stage_spawn(sp, list, spark_handler, 0x06043A34u);
    if (spark) {
        spark->b.x = x;
        spark->b.y = y;
        spark->b.z = z;
    }
}

/* 0x0603508C: the child has run into it: off it goes, with a spark. */
static void clock_knock(struct stage_play *sp, struct obj_node *clock)
{
    struct obj_body *b = &clock->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    /* The game takes the clock's x for its y and z too. */
    const int32_t d[3] = { b->x - pl->x, b->x - pl->y, b->x - pl->z };
    int64_t square = 0;
    for (int i = 0; i < 3; i++)
        square += (int64_t)d[i] * d[i];
    int32_t length = (int32_t)(math_sqrt((uint32_t)(square >> 32)) << 16), way[3];
    for (int i = 0; i < 3; i++)
        way[i] = math_div64(d[i] >> 16, (uint32_t)d[i] << 16, length);
    spawn_hit_spark(sp, OBJ_LIST_STAGE, b->x + way[0] * 32, b->y + way[1] * 32, b->z + way[2] * 32);
    b->vx = way[0] * 12;
    b->vy = way[1] * 12;
    b->vz = way[2] * 12;
    clock_fly(sp, clock);
}

/* 0x06034FD2: over the ground at its height, faster downhill than up. It rests for 128
 * ticks of every 2048. */
static void clock_drift(struct stage_play *sp, struct obj_node *clock)
{
    struct obj_body *b = &clock->b;
    int32_t ceil, floor;
    ground_height(&sp->ground, b->x, b->z, b->y, &ceil, &floor);
    int32_t rise = floor - b->course_pos, high = floor - 144 * UNIT;
    b->course_pos = floor;
    if (b->y > high)
        b->vy -= 0x2000;
    else if (b->y < high)
        b->vy += 0x2000;
    if (b->vy > 2 * UNIT)
        b->vy = 2 * UNIT;
    if (b->vy < -2 * UNIT)
        b->vy = -2 * UNIT;
    b->y += b->vy;

    int32_t slope = (rise >> 16) * 1024;
    if (slope < 0 && math_mul_hi(b->z - sp->pl_obj->b.z, b->z - sp->pl_obj->b.z) >= 0x90000)
        slope = 0;
    uint32_t speed = (uint32_t)(UNIT + slope) * (uint32_t)((int8_t)b->work0[CLOCK_PACE] * 8 + 16);
    b->vx = (b->work68 & 0x780) ? (int32_t)(speed >> 4) : 0;
}

/* func_06034EC6: rocking, it turns toward the child and goes there. */
static void clock_chase(struct stage_play *sp, struct obj_node *clock)
{
    struct obj_body *b = &clock->b;
    if (b->work64 > 0) {
        b->work64--;
        return;
    }
    if (sp->pl.anim.motion_req == 0x4B || sp->pl.anim.motion_req == 0x49) {
        clock->b.work64 = CLOCK_REST;
        clock_drift(sp, clock);
        return;
    }
    if (b->rot_x >= 0x1000)
        b->work0[CLOCK_PUSH] = (uint8_t)-32;
    else if (b->rot_x <= -0x1000)
        b->work0[CLOCK_PUSH] = 32;
    int rock = w0_s16(clock, CLOCK_ROCK) + (int8_t)b->work0[CLOCK_PUSH];
    rock = rock > 0x200 ? 0x200 : rock < -0x200 ? -0x200 : rock;
    w0_set16(clock, CLOCK_ROCK, (int16_t)rock);
    b->rot_x = (int16_t)(b->rot_x + rock);
    b->work68++;
    if (!(b->work68 & 0x3FF))
        b->work0[CLOCK_PACE]++;
    if (stage_obj_near_player(sp, b->x, b->y, b->z, 32 * UNIT) >= 0) {
        b->work0[CLOCK_STATE] = CLOCK_KNOCKED;
        clock_knock(sp, clock);
        return;
    }
    const struct obj_body *pl = &sp->pl_obj->b;
    int turn = math_atan2(pl->x - b->x, pl->z - b->z) - 0x4000 - b->rot_y;
    int short_way = (int16_t)(turn < 0 ? -turn : turn) >= 0;
    b->rot_y = (int16_t)(b->rot_y + ((turn >= 0) == short_way ? 0x100 : -0x100));
    int32_t s, c;
    math_sincos_fx((int16_t)(b->rot_y + 0x4000), &s, &c);
    b->x += c * (int16_t)(b->vx >> 16);
    b->z += s * (int16_t)(b->vx >> 16);
    clock_drift(sp, clock);
}

/* 0 while there is nothing of it to see. */
static int clock_step(struct stage_play *sp, struct obj_node *clock)
{
    struct obj_body *b = &clock->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    uint8_t *state = &b->work0[CLOCK_STATE];
    switch (*state) {
    case CLOCK_ABOVE: {
        int32_t ceil, floor;
        b->x = pl->x;
        b->z = pl->z;
        ground_height(&sp->ground, b->x, b->z, b->y, &ceil, &floor);
        b->y = floor - 128 * UNIT;
        if (child_is_out(sp))
            *state = CLOCK_GROWING;
        return 0;
    }
    case CLOCK_SHRINKING:
        if (child_is_out(sp)) {
            *state = CLOCK_GROWING;
        } else {
            b->work72 -= 0x200;
            if (b->work72 <= 0) {
                b->work72 = 0;
                *state = CLOCK_ABOVE;
                return 0;
            }
        }
        break;
    case CLOCK_GROWING:
        if (!child_is_out(sp)) {
            *state = CLOCK_SHRINKING;
        } else if (b->work72 >= UNIT) {
            b->work72 = UNIT;
            *state = CLOCK_CHASING;
        } else {
            b->work72 += 0x1000;
        }
        break;
    case CLOCK_CHASING:
        clock_pace(sp, clock);
        if (b->work0[CLOCK_MARE] != (uint8_t)sp->dualized) {
            b->work0[CLOCK_MARE] = (uint8_t)sp->dualized;
            clock_rest(clock);
        }
        if (!child_is_out(sp)) {
            *state = CLOCK_SHRINKING;
            clock_rest(clock);
        } else {
            clock_chase(sp, clock);
            clock_glow(sp, clock);
        }
        break;
    case CLOCK_KNOCKED:
        clock_pace(sp, clock);
        clock_fly(sp, clock);
        if ((uint32_t)(math_fxmul(b->vx, b->vx) + math_fxmul(b->vz, b->vz)) >> 10 == 0) {
            b->vx = b->vy = b->vz = 0;
            *state = CLOCK_CHASING;
            clock->b.work64 = CLOCK_REST;
        }
        break;
    case CLOCK_CAUGHT:
        b->rot_y += 0x800;
        clock_glow(sp, clock);
        break;
    }
    return 1;
}

/* func_06035198 */
static void clock_draw(struct stage_play *sp, struct obj_node *clock)
{
    struct obj_body *b = &clock->b;
    int16_t hands = (int16_t)(w0_s16(clock, CLOCK_HANDS) - 128);
    w0_set16(clock, CLOCK_HANDS, hands);
    if (!stage_drawing(sp))
        return;
    int32_t size = math_fxmul(b->work72, 0x18000);
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_rot_z(&sp->ms, b->rot_z);
    mtx_rot_y(&sp->ms, (int16_t)-(b->rot_y + 0x8000));
    mtx_rot_x(&sp->ms, b->rot_x);
    mtx_scale(&sp->ms, size, 0x18000, size);
    stage_draw_model(sp, 0x0608B194u, w0_s16(clock, CLOCK_WAIT), b->gouraud);
    mtx_push(&sp->ms);
    mtx_rot_z(&sp->ms, (int16_t)(hands * 16));
    stage_draw_model_points(sp, 0x0608B1F0u, b->gouraud, NULL);
    mtx_pop(&sp->ms);
    mtx_rot_z(&sp->ms, hands);
    stage_draw_model_points(sp, 0x0608B24Cu, b->gouraud, NULL);
    mtx_pop(&sp->ms);
}

/* func_06034CB8. (Its ringing, louder nearby, isn't ported: snd_play_positional.) */
static void clock_handler(struct obj_sys *sys, struct obj_node *clock, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct obj_body *b = &clock->b;
    int16_t wait = w0_s16(clock, CLOCK_WAIT);
    if (wait > 0) {
        w0_set16(clock, CLOCK_WAIT, (int16_t)(wait - 1));
        if (b->work72 <= 0) {
            b->x = sp->pl_obj->b.x;
            b->y = sp->pl_obj->b.y;
            b->z = sp->pl_obj->b.z;
            return;
        }
    } else {
        if (!clock_step(sp, clock))
            return;
        int32_t ceil, floor;
        ground_height(&sp->ground, b->x, b->z, b->y, &ceil, &floor);
        if (b->y > floor - 40 * UNIT)
            b->y = floor - 40 * UNIT;
        if (b->y < ceil + 40 * UNIT)
            b->y = ceil + 40 * UNIT;
    }
    clock_draw(sp, clock);
}

/* ---- The light under the clock (func_06035280), which catches the child ---- */

#define BEAM_COUNT  12      /* s16: how long the child has left to get out of it */
#define BEAM_RINGS  8
#define BEAM_POINTS 17

/* Its cone: a ring on the ground, following it, and one at the clock. */
static void beam_draw(struct stage_play *sp, const struct obj_node *beam, const struct obj_node *clock)
{
    const uint8_t *model = gmem_at(&sp->mem, 0x06080000u, 4);
    const uint8_t *from = gmem_at(&sp->mem, 0x06090388u, BEAM_POINTS * 12);
    const uint8_t *ring = gmem_at(&sp->mem, 0x060902BCu, BEAM_RINGS * 12);
    if (!model || !from || !ring)
        return;
    const struct obj_body *b = &beam->b;
    uint8_t points[BEAM_POINTS * 12];
    memcpy(points, from, sizeof points);
    int32_t s, c, top = clock->b.y + 48 * UNIT - b->y;
    if (top >= 0)
        top = INT32_MIN;        /* the game divides it by 1 as a negative number: it overflows */
    math_sincos_fx(b->rot_y, &s, &c);
    for (int i = 0; i < BEAM_RINGS; i++, ring += 12) {
        int32_t x = (int32_t)be32(ring), z = (int32_t)be32(ring + 8), ceil, floor;
        ground_height(&sp->ground,
                      b->x + math_fxmul(math_fxmul(x, c) - math_fxmul(z, s), b->work72),
                      b->z + math_fxmul(math_fxmul(x, s) + math_fxmul(z, c), b->work72),
                      b->y, &ceil, &floor);
        store_be32(points + 4 + 12 * i, (uint32_t)(floor - b->y));
        store_be32(points + 4 + 12 * (BEAM_RINGS + i), (uint32_t)top);
    }
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_scale(&sp->ms, b->work72, UNIT, b->work72);
    stage_draw_model_points(sp, be32(model), b->gouraud, points);
    mtx_pop(&sp->ms);
}

/* func_06035574: the child stays where the clock caught it. */
static void caught_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct obj_body *pl = &((struct stage_play *)user)->pl_obj->b;
    pl->x = obj->b.x;
    pl->y = obj->b.y;
    pl->z = obj->b.z;
}

/* func_0603547A: the light first throws the child down; caught in it again soon after, the
 * night is over. */
static void beam_catch(struct stage_play *sp, struct obj_node *beam, struct obj_node *clock)
{
    const struct obj_body *b = &beam->b;
    if (w0_s16(beam, BEAM_COUNT) == 0) {
        if (stage_obj_near_player(sp, b->x, b->y, b->z, 80 * UNIT) >= 0) {
            sfx_play(3, 1, 12);     /* 0x06035508 */
            w0_set16(beam, BEAM_COUNT, 0x78);
            player_throw_down(&sp->pl, sp->pl_obj, (int16_t)(0x4000 - clock->b.rot_y));
        }
        return;
    }
    if (stage_obj_near_player(sp, b->x, b->y, b->z, 40 * UNIT) < 0)
        return;
    sp->pl.flags |= PLAYER_INPUT_LOCK;
    sp->pl.held = 0;
    struct obj_node *hold = stage_spawn(sp, OBJ_LIST_STAGE, caught_handler, 0x06035574u);
    if (hold) {
        hold->b.x = sp->pl_obj->b.x;
        hold->b.y = sp->pl_obj->b.y;
        hold->b.z = sp->pl_obj->b.z;
    }
    clock->b.work0[CLOCK_STATE] = CLOCK_CAUGHT;
    sp->gs.time_left = 0;
}

/* func_06035294 */
static void beam_handler(struct obj_sys *sys, struct obj_node *beam, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct obj_node *clock = sp->night.clock;
    struct obj_body *b = &beam->b;
    if (!child_is_out(sp)) {
        if (b->work72 < 0x200)
            return;
        b->work72 -= 0x200;
    } else {
        int state = clock->b.work0[CLOCK_STATE];
        if (state == CLOCK_ABOVE || state == CLOCK_KNOCKED)
            return;
        b->work72 = b->work72 + 0x40 < UNIT ? b->work72 + 0x40 : UNIT;
    }
    if (!sp->gs.draw_pass)
        return;
    int32_t ceil, floor;
    b->x = clock->b.x;
    b->z = clock->b.z;
    ground_height(&sp->ground, b->x, b->z, b->y, &ceil, &floor);
    b->y = floor;
    int32_t size = b->work72;
    if (clock->b.work0[CLOCK_STATE] == CLOCK_CHASING && clock->b.work64 <= 0 && size == UNIT) {
        int16_t count = w0_s16(beam, BEAM_COUNT);
        w0_set16(beam, BEAM_COUNT, count > 0 ? (int16_t)(count - 1) : 0);
        beam_catch(sp, beam, clock);
    }
    if (stage_drawing(sp))
        beam_draw(sp, beam, clock);
}

/* func_06034C4C */
static void clock_init_handler(struct obj_sys *sys, struct obj_node *clock, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct obj_body *b = &clock->b;
    b->gouraud = CLOCK_SHADING / 8;
    b->x = sp->pl_obj->b.x;
    b->y = b->course_pos = sp->pl_obj->b.y - 128 * UNIT;
    b->z = sp->pl_obj->b.z;
    clock_glow(sp, clock);
    clock_rest(clock);
    w0_set16(clock, CLOCK_WAIT, CLOCK_FIRST_WAIT);
    b->work0[CLOCK_PUSH] = (uint8_t)-32;
    clock->handler = clock_handler;
    clock->handler_id = 0x06034CB8u;
    sp->night.clock = clock;
    struct obj_node *beam = stage_spawn(sp, OBJ_LIST_STAGE, beam_handler, 0x06035294u);
    if (beam)
        beam->b.gouraud = BEAM_SHADING / 8;
}

void spawn_alarm_clock(struct stage_play *sp)
{
    stage_spawn(sp, OBJ_LIST_MANAGER, clock_init_handler, 0x06034C4Cu);
}

/* ---- The time running out ---- */

/* func_0603E500, on the stage list: the camera comes in to the child. */
static void camera_in_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    sp->cam.dist = (int16_t)(sp->cam.dist - 2);
    if (sp->cam.dist < 0xC0) {
        sp->cam.dist = 0xC0;
        obj_free(sys, obj);
    }
}

#define FADE_LEVEL 2
#define FADE_TICKS 6

/* func_06033054, func_06033142: the picture goes white. */
static void night_fade_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (obj->handler_id == 0x06033054u) {
        w0_set16(obj, FADE_LEVEL, -1);
        w0_set16(obj, FADE_TICKS, 128);
        obj->handler_id = 0x06033142u;
        return;
    }
    int16_t level = (int16_t)(w0_s16(obj, FADE_LEVEL) + 2), left = (int16_t)(w0_s16(obj, FADE_TICKS) - 1);
    w0_set16(obj, FADE_LEVEL, level);
    if (!sp->gs.draw_pass)
        for (int i = 0; i < 3; i++)
            sp->colour_offset[i] = level;
    if (!left)
        obj_free(sys, obj);
    else
        w0_set16(obj, FADE_TICKS, left);
}

#define ENDING_TICKS 130

/* func_0602C534, and the overlays' handlers after it (PRG1P 0x060B01FC) */
void night_step(struct stage_play *sp)
{
    if (sp->night.ending) {
        if (--sp->night.ending == 0) {
            sp->night.over = 1;
            if (sp->live.status)
                sp->live.status = LIVE_NIGHT_OVER;
        }
        return;
    }
    if (sp->night.over)
        return;
    const struct obj_body *pl = &sp->pl_obj->b;
    int child = (pl->work0[7] & 0x70) != 0;
    if (pl->y >= 0x7C000000 || (sp->gs.time_left <= 0 && child)) {
        stage_spawn(sp, OBJ_LIST_STAGE, night_fade_handler, 0x06033054u);
        sp->night.ending = ENDING_TICKS;
    } else if (sp->gs.time_left <= 0) {
        sfx_stop(1);            /* 0x0602C55E */
        sp->score.bonus_time = 0;
        sp->gs.time_left = TIME_LEFT_DREAM;
        player_fall(sp);
        stage_spawn(sp, OBJ_LIST_STAGE, camera_in_handler, 0x0603E500u);
    }
}

void dream_result(const struct stage_play *sp, struct dream_result *out)
{
    *out = (struct dream_result){
        .end = sp->night.over ? DREAM_NIGHT_OVER : sp->live.status == LIVE_CLEAR ? DREAM_CLEAR : DREAM_GOING,
        .stage = sp->gs.stage, .mares_done = (uint8_t)sp->mares_done, .total = score_total(sp),
    };
    for (int i = 0; i < 4; i++)
        out->mare_points[i] = sp->score.mare_points[i];
}
