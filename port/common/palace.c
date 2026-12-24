/* The Ideya Palace, and what going into it sets off (asm/game/0603D82C.s, 0603D8A0.s,
 * 0603E438.s): NiGHTS set free, a lap, the end of a mare and of the dream. */
#include "stage_internal.h"

#include <string.h>

#include "be.h"
#include "sfx.h"

#define UNIT 0x10000
#define MARE_TICKS 7200

/* work0 */
#define SHOWN_MARE      1       /* whose colours it has */
#define SIDE            2       /* of the course NiGHTS is on, inside; 0 outside */
#define WAY_THROUGH     3       /* the side NiGHTS last left by */
#define BEAM_SCALE      4       /* s32, at the end of the dream */
#define TICKS           8       /* s16, the same */
#define COMPANION_SENT  10
#define SET_FREE        11      /* NiGHTS, this tick */
#define PLACED_YAW      12      /* s16: its placement's, on top of the course's */
#define companion_here  anim_index
#define hit_ticks       anim_timer

#define SHAPES_LOCKED   0x0603D920u
#define SHAPES_OPEN     0x0603D930u
#define SHAPES_NIGHTS   0x0603D94Cu
#define GROUND_BOXES    0x0603D910u
#define ROOF            (22 * UNIT)     /* the player stays this far above its place, or under it */

#define GLOW_TEXTURE    237     /* 0x060ED768 in the models' textures */
#define MARE_TEXTURE    297     /* 0x060ED948 */

/* ---- The camera when a mare ends ---- */

/* .L0603E5DC: NiGHTS and the freed child are lit anew in turn. */
static void mare_light_players(struct stage_play *sp)
{
    uint32_t sel = (sp->gs.tick_count >> 1) & 1u;
    struct obj_node *objs[2] = { sp->pl_obj, sp->p2.obj };
    for (uint32_t k = 0; k < 2u; k++) {
        if (!objs[k]) {
            continue;
        }
        if (k == sel) {
            objs[k]->b.draw_flags &= (uint8_t)~OBJ_DRAW_KEEP_LIGHT;
        } else {
            objs[k]->b.draw_flags |= OBJ_DRAW_KEEP_LIGHT;
        }
    }
}

/* func_0603E688: ease camera distance back out to 0x100 after mare clear. */
static void mare_cam_out_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    int16_t d = (int16_t)(sp->cam.dist + 2);
    if (d >= 0x0100) {
        sp->cam.dist = 0x0100;
        sp->pl_obj->b.draw_flags &= (uint8_t)~OBJ_DRAW_KEEP_LIGHT;
        obj_free(sys, obj);
        return;
    }
    sp->cam.dist = d;
    mare_light_players(sp);
}

/* func_0603E66C: hold close camera distance for 100 ticks. */
static void mare_cam_hold_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    uint16_t t = (uint16_t)(w0_s16(obj, 0) - 1);
    if (t == 0u) {
        obj->handler = mare_cam_out_handler;
        obj->handler_id = 0x0603E688u;
    } else {
        w0_set16(obj, 0, (int16_t)t);
    }
    mare_light_players(sp);
}

/* func_0603E638: pull camera distance in to 0xA0 on mare clear. */
static void mare_cam_in_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    int16_t d = (int16_t)(sp->cam.dist - 6);
    if (d < 0x00A0) {
        sp->cam.dist = 0x00A0;
        w0_set16(obj, 0, 0x0064);
        obj->handler = mare_cam_hold_handler;
        obj->handler_id = 0x0603E66Cu;
    } else {
        sp->cam.dist = d;
    }
    mare_light_players(sp);
}


/* func_0603E4D0, on the stage list: back out to the usual distance. */
static void camera_out_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    sp->cam.dist = (int16_t)(sp->cam.dist + 2);
    if (sp->cam.dist >= 0x100) {
        sp->cam.dist = 0x100;
        obj_free(sys, obj);
    }
}

void spawn_camera_out(struct stage_play *sp)
{
    stage_spawn(sp, OBJ_LIST_STAGE, camera_out_handler, 0x0603E4D0u);
}

/* ---- The picture going white, and black ---- */

#define FADE_LEVEL  2
#define FADE_STEP   4
#define FADE_TICKS  6

static void fade_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    obj->handler_id = obj->handler_id == 0x0603D82Cu ? 0x0603D83Eu :
                      obj->handler_id == 0x060331F6u ? 0x06033218u : obj->handler_id;
    int left = w0_s16(obj, FADE_TICKS) - 1;
    if (!left) {
        obj_free(sys, obj);
        return;
    }
    w0_set16(obj, FADE_TICKS, (int16_t)left);
    int16_t level = (int16_t)(w0_s16(obj, FADE_LEVEL) + w0_s16(obj, FADE_STEP));
    w0_set16(obj, FADE_LEVEL, level);
    for (int i = 0; i < 3; i++)
        sp->colour_offset[i] = level;
}

static void spawn_fade(struct stage_play *sp, enum obj_list_id list, uint32_t id,
                       int level, int step, int ticks)
{
    struct obj_node *n = stage_spawn(sp, list, fade_handler, id);
    if (!n)
        return;
    w0_set16(n, FADE_LEVEL, (int16_t)level);
    w0_set16(n, FADE_STEP, (int16_t)step);
    w0_set16(n, FADE_TICKS, (int16_t)ticks);
}

/* func_0603D82C, on the manager list */
void spawn_whitening(struct stage_play *sp)
{
    spawn_fade(sp, OBJ_LIST_MANAGER, 0x0603D82Cu, 0xFF, -16, 16);
}

/* ---- The palace ---- */

/* func_0603E6C4: the collected things come back, and what the switches did is undone. */
static void lap(struct stage_play *sp)
{
    const struct obj_body *pl = &sp->pl_obj->b;
    /* Also clears play_state[11] and D_060DB55E. */
    memset(sp->switches, 0, sizeof sp->switches);
    spawn_lap_reset(&sp->spawn, (int16_t)((uint32_t)pl->x >> 16), (int16_t)((uint32_t)pl->z >> 16));
}

/* func_0603E9D0: Nightmaren n leaves the palace for where it goes next. */
static void send_nightmaren(struct stage_play *sp, const struct obj_node *obj, unsigned n)
{
    sp->nightmaren.mgr_mask |= (uint8_t)(1u << n);
    sp->nightmaren.mgr_cmd = 1;
    if (!obj->b.work0[SET_FREE])
        sfx_play(4, 1, 30);     /* 0x0603EA4E */
}

/* 0x0603DB1C: the child bounces off the locked palace. */
static void throw_child_back(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *pl = &sp->pl_obj->b;
    struct player_state *ps = &sp->pl;
    sfx_play(3, 1, 12);         /* 0x0603DB2C */
    ps->anim.motion_req = 0xAE;
    ps->anim.motion_cur = 0;
    ps->motion_wait = 0x9E;
    ps->flags = PLAYER_INPUT_LOCK;
    ps->held = 0;
    ps->trig = 0;
    ps->action = -127;
    ps->thrust = -2 * UNIT;
    pl->vy = -2 * UNIT;
    int16_t to = math_atan2(obj->b.x - pl->x, obj->b.z - pl->z);
    pl->rot_y = (int16_t)-to;
    int32_t s, c;
    math_sincos_fx(to, &s, &c);
    pl->x = obj->b.x - math_fxmul(144 * UNIT, c);
    pl->z = obj->b.z - math_fxmul(144 * UNIT, s);
    obj->b.hit_ticks = 8;
}

static void palace_contact(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    int child = pl->work0[6] != 0 && !sp->gs.freeze;
    uint32_t shapes = !child ? SHAPES_NIGHTS : sp->dualized < 0 ? SHAPES_LOCKED : SHAPES_OPEN;
    int r = solid_collide(sp, obj, shapes, UNIT, b->x, b->y, b->z, 4,
                          (int16_t)(b->rot_y + w0_s16(obj, PLACED_YAW)), b->rot_z, NULL);
    if (r == 0 && shapes == SHAPES_LOCKED)
        throw_child_back(sp, obj);
}

/* The ground there, and the roof over whoever stands in it. */
static void palace_ground(struct stage_play *sp, const struct obj_node *obj)
{
    const struct obj_body *b = &obj->b;
    struct obj_body *pl = &sp->pl_obj->b;
    if (sp->nights && sp->nights_size >= GROUND_BOXES - 0x06004000u + 14u)
        stage_add_solid(sp, obj, sp->nights + (GROUND_BOXES - 0x06004000u));
    int32_t dx = pl->x - b->x, dz = pl->z - b->z;
    if (dx > -82 * UNIT && dx < 82 * UNIT && dz > -82 * UNIT && dz < 82 * UNIT && pl->y > b->y - ROOF)
        pl->y = b->y - ROOF;
}

/* 0x0603DCE4: NiGHTS flying through the palace the same way as last time has gone
 * round the course. */
static void count_lap(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    if (sp->gs.freeze || pl->work0[6])
        return;
    int8_t side = path_dist(&sp->path, b->course, b->course_pos, pl->course, pl->course_pos) >= 0 ? 1 : -1;
    int8_t last = (int8_t)b->work0[SIDE];
    b->work0[SIDE] = (uint8_t)side;
    if (!last || last == side)
        return;
    int8_t way = (int8_t)b->work0[WAY_THROUGH];
    b->work0[WAY_THROUGH] = (uint8_t)side;
    if (!way || way == side)
        lap(sp);
}

/* func_0603E438: the child becomes NiGHTS. */
static void set_nights_free(struct stage_play *sp, struct obj_node *obj)
{
    const struct obj_body *b = &obj->b;
    if (!sp->pl_obj->b.work0[6] || sp->gs.freeze)
        return;
    player_enter_flight(&sp->pl, sp->pl_obj, &sp->pw, b->course_pos, b->course, b->y - 80 * UNIT);
    obj->b.work0[SET_FREE] = 1;
    sfx_play(4, 1, 58);         /* 0x0603E486 */
    sp->cam.yaw_offset = 0;
    spawn_camera_out(sp);
}

static void forget_ways(struct obj_node *obj)
{
    obj->b.work0[SIDE] = 0;
    obj->b.work0[WAY_THROUGH] = 0;
}

/* func_0603E74E: the ways the course branches in the new mare (D_06018CBC). */
static void open_branches(struct stage_play *sp)
{
    const uint8_t *by_stage = stage_mem(sp, 0x0603ECE0u + (sp->gs.stage >> 1) * 4u, 4);
    const uint8_t *p = by_stage ? stage_mem(sp, be32(by_stage) + (uint32_t)sp->mare * 4u, 4) : NULL;
    if (p)
        sp->path.branch_flags = (uint16_t)((sp->path.branch_flags & be16(p)) | be16(p + 2));
}

void palace_draw(struct stage_play *sp, const struct obj_node *obj, int32_t beam)
{
    const struct obj_body *b = &obj->b;
    if (!stage_drawing(sp))
        return;
    /* func_0603E270: its lights, by the mare won, take turns every 8 ticks. */
    tex_palace_shading(&sp->tex, sp->gs.tick_count, sp->dualized ? sp->mares_done + 1 : 0);
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_rot_y(&sp->ms, b->rot_y + w0_s16(obj, PLACED_YAW));
    stage_draw_model(sp, 0x06083DA0u, 256, b->gouraud);
    if (b->hit_ticks && !beam)
        stage_draw_model_points(sp, 0x06083EA4u, b->gouraud, NULL);
    stage_draw_model_points(sp, 0x06084AACu, b->gouraud, NULL);
    stage_draw_model_points(sp, 0x06084DCCu, b->gouraud, NULL);
    if (beam) {
        mtx_translate(&sp->ms, 0, -20 * UNIT, 0);
        mtx_scale(&sp->ms, beam, beam, beam);
        for (int i = 0; i < 16; i++) {
            stage_draw_model_points(sp, 0x06084ED0u, b->gouraud, NULL);
            mtx_translate(&sp->ms, 0, -128 * UNIT, 0);
        }
    }
    mtx_pop(&sp->ms);
}

/* ---- The end of the dream ----
 * NiGHTS waits in the palace, then goes up in a beam of light. vy, which the palace has
 * no other use for, is the height NiGHTS is held at (0x0603E130). */

static void dream_end_step(struct stage_play *sp, struct obj_node *obj, int32_t beam)
{
    const struct obj_body *b = &obj->b;
    struct obj_body *pl = &sp->pl_obj->b;
    sp->gs.time_left++;         /* the clock stands still */
    pl->course_pos = b->course_pos;
    pl->x = b->x;
    pl->y = b->vy;
    pl->z = b->z;
    palace_ground(sp, obj);
    palace_draw(sp, obj, beam);
}

/* func_0603E19C */
static void dream_beam_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    int32_t scale = w0_s32(obj, BEAM_SCALE) + 0x800;
    if (scale > UNIT)
        scale = UNIT;
    w0_set32(obj, BEAM_SCALE, scale);
    int left = w0_s16(obj, TICKS) - 1;
    if (left == 1)
        spawn_fade(sp, OBJ_LIST_STAGE, 0x060331F6u, 0, -4, 64);
    if (left < -64) {
        if (sp->live.status)
            sp->live.status = LIVE_CLEAR;
        return;
    }
    if (left < 0)
        obj->b.vy -= 16 * UNIT;
    w0_set16(obj, TICKS, (int16_t)left);
    dream_end_step(sp, obj, scale);
}

/* func_0603E140 */
static void dream_end_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    int left = w0_s16(obj, TICKS) - 1;
    if (left < 0) {
        sp->nightmaren.mgr_mask = 31;
        sp->nightmaren.mgr_cmd = 2;
        sfx_play(4, 1, 36);     /* 0x0603E164 */
        /* Also fades the music out. */
        obj->handler = dream_beam_handler;
        obj->handler_id = 0x0603E19Cu;
        left = 64;
    }
    w0_set16(obj, TICKS, (int16_t)left);
    dream_end_step(sp, obj, w0_s32(obj, BEAM_SCALE));
}

/* 0x0603DEDC */
static void end_dream(struct stage_play *sp, struct obj_node *obj)
{
    struct player_state *ps = &sp->pl;
    struct obj_node *pl = sp->pl_obj;
    w0_set32(obj, BEAM_SCALE, 0);
    w0_set16(obj, TICKS, 0x78);
    if (ps->dash)
        player_dash_end(ps);
    ps->flags |= PLAYER_MOVE_LOCK | PLAYER_INPUT_LOCK;
    pl->b.rot_z = 0;
    w0_set16(pl, 4, 0);
    ps->anim.motion_req = 0x10;
    ps->motion_wait = -1;
    ps->steer_lock = 0;
    ps->held = 0;
    ps->trig = 0;
    ps->mode = PLAYER_MODE_FLIGHT;
    obj->b.vy = pl->b.y;
    sfx_stop(1);                /* 0x0603DF7E */
    obj->handler = dream_end_handler;
    obj->handler_id = 0x0603E140u;
}

/* .L0603DE18: NiGHTS is back with the mare's Ideya. */
static void end_mare(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    sp->score.event |= MARE_DONE;
    sp->gs.time_left = MARE_TICKS;
    sp->dualized = -1;
    pl->course_pos = b->course_pos;
    pl->y = b->y - 80 * UNIT;
    if (sp->mare != 3 && !pl->work0[6]) {
        player_mare_clear(sp);
        stage_spawn(sp, OBJ_LIST_EFFECT, mare_cam_in_handler, 0x0603E638u);
    } else {
        forget_ways(obj);
        set_nights_free(sp, obj);
        lap(sp);
    }
    spawn_whitening(sp);
    if (!b->work0[COMPANION_SENT]) {
        send_nightmaren(sp, obj, 0);
        b->work0[COMPANION_SENT] = 0xFF;
    }
    send_nightmaren(sp, obj, (unsigned)sp->mare + 1);
    score_next_mare(sp);
    sp->mares_done = (int8_t)(sp->mare + 1);
    if (sp->mare < 3)
        sp->mare++;
    open_branches(sp);
    if (!spawn_capture(sp, (unsigned)sp->mares_done, 1))
        end_dream(sp, obj);
}

/* .L0603DDCC: the child goes in, and NiGHTS comes out. */
static void start_flight(struct stage_play *sp, struct obj_node *obj)
{
    sp->dualized = -1;
    set_nights_free(sp, obj);
    forget_ways(obj);
    sp->gs.time_left = MARE_TICKS;
    spawn_whitening(sp);
    send_nightmaren(sp, obj, 0);
    obj->b.work0[COMPANION_SENT] = 0xFF;
    lap(sp);
}

/* The two palettes the game works out: the glow, every tick, and the mare's colours. */
static void palace_palettes(struct stage_play *sp, struct obj_node *obj, int glow)
{
    uint16_t colours[16];
    if (glow) {
        const uint8_t *from = stage_mem(sp, 0x0603E3D8u, 64);
        for (int i = 0; from && i < 16; i++)
            colours[i] = tex_lerp(be16(from + 2 * i), be16(from + 32 + 2 * i), (sp->gs.tick_count & 7) * 32);
        if (from)
            tex_set_palette(&sp->tex, GLOW_TEXTURE, colours);
        return;
    }
    if (obj->b.work0[SHOWN_MARE] == (uint8_t)sp->mare)
        return;
    obj->b.work0[SHOWN_MARE] = (uint8_t)sp->mare;
    const uint8_t *p = stage_mem(sp, 0x0603D900u + 4u * (unsigned)sp->mare, 4);
    p = p ? gmem_at(&sp->mem, be32(p), 32) : NULL;
    for (int i = 0; p && i < 16; i++)
        colours[i] = be16(p + 2 * i);
    if (p)
        tex_set_palette(&sp->tex, MARE_TEXTURE, colours);
}

/* func_0603D9B6 */
static void palace_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (obj->spawn_slot != 0u && obj->spawn_slot <= sp->spawn.count) {
        struct spawn_slot *sl = &sp->spawn.slots[obj->spawn_slot - 1u];
        if (sl->state == -128) {
            sl->state = 1;
            if (sp->palace == obj)
                sp->palace = NULL;
            obj_free(sys, obj);
            return;
        }
        if (sl->state != 0) {   /* too far: it stays, but does nothing */
            if (sp->palace == obj)
                sp->palace = NULL;
            return;
        }
    }
    sp->palace = obj;
    b->work0[SET_FREE] = 0;
    struct obj_body *pl = &sp->pl_obj->b;

    if (!b->companion_here && stage_obj_near_player(sp, b->x, b->y, b->z, 256 * UNIT) >= 0) {
        b->companion_here = 0xFF;
        if (sp->opening_state) {    /* a start in flight comes after the child has been here */
            sp->nightmaren.mgr_mask = 1;
            sp->nightmaren.mgr_cmd = 2;
        }
        spawn_companion(sp);
    }
    if (b->hit_ticks)
        b->hit_ticks--;
    palace_palettes(sp, obj, 1);
    palace_contact(sp, obj);
    palace_ground(sp, obj);
    palace_palettes(sp, obj, 0);

    int inside = pl->y < b->y && near_2d(b->x - pl->x, b->z - pl->z, 0x400);
    if (!inside) {
        b->work0[SIDE] = 0;
    } else {
        count_lap(sp, obj);
        int hurt = sp->pl_obj->handler_id == 0x0602543Au || sp->pl_obj->handler_id == 0x0602552Au;
        if (!((uint32_t)pl->work64 >> 24) && pl->y >= b->y - 160 * UNIT && !hurt) {
            if (sp->dualized == 0)
                start_flight(sp, obj);
            else if (sp->dualized > 0)
                end_mare(sp, obj);
        }
    }

    if (near_2d(b->x - pl->x, b->z - pl->z, 0x1000))
        light_request(&sp->light, 0, 6, 95);
    if (sp->p2.obj && near_2d(b->x - sp->p2.obj->b.x, b->z - sp->p2.obj->b.z, 0x1000))
        light_request(&sp->light, 1, 6, 95);
    palace_draw(sp, obj, 0);
}

/* func_0603D8A0 */
static void palace_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    obj->b.gfx = 0;
    obj->b.work0[0] = 1;
    obj->b.work0[SHOWN_MARE] = (uint8_t)sp->mare;
    w0_set16(obj, PLACED_YAW, obj->b.rot_y);
    forget_ways(obj);
    path_place_obj(&sp->path, obj);
    obj->handler = palace_handler;
    obj->handler_id = 0x0603D9B6u;
}

int palace_bind(struct obj_node *obj)
{
    if (obj->handler_id != 0x0603D8A0u)
        return 0;
    obj->handler = palace_init_handler;
    return 1;
}
