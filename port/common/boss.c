/* What the boss stages share: the stage around the fight (its time limit, the camera
 * between NiGHTS and the boss, the fades), jointed animation, lit models, sounds heard
 * from where they are, and what a boss leaves behind. */
#include <string.h>

#include "be.h"
#include "boss_internal.h"
#include "sfx.h"

#define UNIT 65536
#define NIGHTS_BASE 0x06004000u
#define COURSE_LISTS 0x06018ECCu    /* D_06018ECC: each stage's course list */

static const struct boss_type *type_of(uint8_t stage)
{
    return stage == 1 ? &gillwing_type : NULL;
}

int boss_stage(uint8_t stage)
{
    return type_of(stage) != NULL;
}

uint32_t boss_rd_base(uint8_t stage)
{
    return stage == 7 ? 0x00210000u : 0x00200000u;
}

/* ---- The camera ---- */

static int32_t limit(int32_t v, int32_t low, int32_t high)
{
    return v < low ? low : v > high ? high : v;
}

/* D_06031298's odd entries: the height to look from. Mostly as far on the other side of
 * NiGHTS as the boss is on this one, so that both are in the picture. */
int32_t boss_cam_height(const struct cam_state *cs, const struct obj_node *target, const struct cam_world *w)
{
    (void)cs;
    int32_t y = target->b.y;
    if (!w->boss)
        return y;
    int32_t across = 2 * y - w->boss->y;
    switch (w->stage) {
    case 1:     /* 0x060313BC */
        return w->freeze ? y : limit(across, INT32_MIN, 0x0400 * UNIT);
    case 3: {   /* 0x060314DC */
        int32_t at = target->b.course_pos;
        int32_t v = y - ((w->boss->y - y) >> 1);
        return w->freeze ? y : limit(v, 0x01B0 * UNIT, at >= 0x0C00 * UNIT && at < 0x1420 * UNIT ? 0x02A0 * UNIT : 0x03A0 * UNIT);
    }
    case 5:     /* 0x06031678 */
        return w->freeze ? 0x0300 * UNIT : limit(w->boss_look ? 2 * y - w->boss_look->y : y, 0x0200 * UNIT, 0x03C0 * UNIT);
    case 7:     /* 0x06031828 */
        return limit(across, 0x0020 * UNIT, 0x03E0 * UNIT);
    case 9: {   /* 0x060319B6, func_06031858 */
        if (target->b.course == 1)
            return 0x0140 * UNIT;
        int32_t v = 0x0280 * UNIT;
        if (!w->freeze) {
            int32_t sn, cs2;
            int32_t away = (int32_t)(math_dist2d((int16_t)(w->boss->x >> 16), (int16_t)(w->boss->z >> 16),
                                                 (int16_t)(target->b.x >> 16), (int16_t)(target->b.z >> 16)) << 16);
            math_sincos_fx(math_atan2(away, y - w->boss->y), &sn, &cs2);
            v = y + math_fxmul(0x0180 * UNIT, sn);
        }
        return limit(v, 0x0120 * UNIT, 0x03E0 * UNIT);
    }
    case 11:
        return 0x0280 * UNIT;
    default: {  /* 0x06031B88 */
        int32_t v = y - 0x0400 * UNIT;
        return v + (v >> 2) + 0x0400 * UNIT;
    }
    }
}

/* func_06030344, .L060306B4: turned from behind NiGHTS toward a point 128 units in front of
 * the boss, within limits. */
int16_t boss_cam_yaw(const struct cam_state *cs, const struct obj_node *target, const struct cam_world *w)
{
    static const int16_t most[8] = { 0x2000, 0x1D00, 0x1000, 0x1200, 0x2000, 0x2000, 0x2800, 0x2800 };
    int straight = (int16_t)(cs->lead_yaw + cs->focus_yaw);
    const struct obj_body *o = w->stage == 5 ? w->boss_look : w->boss;
    if (!o || w->stage == 11 || (w->stage == 9 && target->b.course) || w->freeze)
        return (int16_t)(straight + cs->yaw_offset);
    int32_t sn, cos;
    math_sincos_fx((int16_t)-o->rot_y, &sn, &cos);
    int32_t dx = o->x - math_fxmul(sn, 128 * UNIT) - cs->focus_x;
    int32_t dz = o->z + math_fxmul(cos, 128 * UNIT) - cs->focus_z;
    int16_t to = (int16_t)(math_atan2(dz, dx) - cs->focus_yaw);
    int16_t end = most[w->stage >> 1 & 7];
    return (int16_t)(straight + limit(to, -end, end));
}

/* ---- Jointed animation ---- */

/* func_06019A0C: goes on from the last animation's pose to the new one's first. */
static void blend_on(struct joint_anim *a)
{
    a->at += a->blend_speed;
    if (a->at >= UNIT)
        a->blending = 0;
}

void joint_anim_step(struct joint_anim *a, struct stage_play *sp, struct obj_node *obj, uint32_t table)
{
    enum { LOOP = 2, GO_ON = 4 };
    const uint8_t *head = gmem_at(&sp->mem, table, 4);
    if (!head)
        return;
    unsigned angles = be32(head) * 3;
    const uint8_t *entry, *poses;
    a->ended = 0;
    for (;;) {
        int start = a->wanted != a->playing;
        entry = gmem_at(&sp->mem, table + 4 + 16 * (uint32_t)a->wanted, 16);
        poses = entry ? gmem_at(&sp->mem, be32(entry), 4 * be16(entry + 8)) : NULL;
        if (!poses || angles > BOSS_JOINTS * 3)
            return;
        int length = be16(entry + 8);
        if (start) {
            a->playing = a->wanted;
            a->at = a->root_y = 0;
            a->blending = 0;
            uint8_t blend = entry[10];
            if (blend) {            /* func_06019A24 */
                memcpy(a->from, a->pose, sizeof a->from);
                a->last = NULL;
                a->blending = (uint8_t)(blend - 1);
                a->blend_speed = (int16_t)(a->speed >> (blend == 4 ? 2 : blend == 8 ? 3 : 4));
                blend_on(a);
            } else {
                a->at += a->speed;
            }
        } else if (a->blending) {
            blend_on(a);
        } else {
            a->at += a->speed;
        }
        int i = a->at >> 16;
        if (i < length)
            break;
        a->ended = 1;
        if (entry[11] != LOOP && entry[11] != GO_ON) {
            a->at = (i - 1) * UNIT;
            break;
        }
        a->last = gmem_at(&sp->mem, be32(poses + 4 * (i <= length ? i - 1 : length - 1)), angles * 2);
        if (entry[11] == LOOP) {
            while (a->at >> 16 >= length)
                a->at -= length * UNIT;
            break;
        }
        a->wanted = (int16_t)be16(entry + 12);
    }
    unsigned i = (uint32_t)a->at >> 16;
    int32_t part = a->at & 0xFFFF;
    const uint8_t *root = be32(entry + 4) ? gmem_at(&sp->mem, be32(entry + 4) + 12 * i, 12) : NULL;
    if (root) {
        int32_t y = (int32_t)be32(root + 4);
        obj->b.y -= y - a->root_y;
        a->root_y = y;
    }
    const uint8_t *to = gmem_at(&sp->mem, be32(poses + 4 * i), angles * 2);
    const uint8_t *was = i ? gmem_at(&sp->mem, be32(poses + 4 * (i - 1)), angles * 2) : a->last;
    if (!to || (i && !was))
        return;
    for (unsigned k = 0; k < angles; k++) {
        int16_t v = was ? (int16_t)be16(was + 2 * k) : a->from[k];
        int16_t d = (int16_t)(be16(to + 2 * k) - (uint16_t)v);
        a->pose[k] = (int16_t)(v + ((d * part) >> 16));
    }
}

/* ---- Hitting ---- */

int boss_can_hurt(const struct stage_play *sp)
{
    uint32_t id = sp->pl_obj->handler_id;
    return id != 0x0602543Au && id != 0x0602552Au && sp->pl.hit_cooldown <= 0;
}

int boss_in_paraloop(const struct stage_play *sp, const struct vec3 *p, int radius)
{
    const struct obj_node *lp = sp->paraloop;
    if (!sp->paraloop_live || !lp || (int32_t)lp->b.gfx < 0xC000 || lp->b.vz < 64)
        return 0;
    int32_t r = (int16_t)(lp->b.vz + radius);
    int32_t d = math_mul_hi(lp->b.x - p->x, lp->b.x - p->x);
    if (d < r * r)
        d += math_mul_hi(lp->b.y - p->y, lp->b.y - p->y);
    if (d < r * r)
        d += math_mul_hi(lp->b.z - p->z, lp->b.z - p->z);
    return d < r * r;
}

/* ---- Fades ---- */

#define FADE_LEVEL 2
#define FADE_STEP  4
#define FADE_TICKS 6

/* func_06033142 */
static void fade_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (obj->handler_id != 0x06033142u) {       /* its first tick only sets it up */
        obj->handler_id = 0x06033142u;
        return;
    }
    int16_t level = (int16_t)(w0_s16(obj, FADE_LEVEL) + w0_s16(obj, FADE_STEP));
    w0_set16(obj, FADE_LEVEL, level);
    if (!sp->gs.draw_pass)
        for (int i = 0; i < 3; i++)
            sp->colour_offset[i] = level;
    int left = w0_s16(obj, FADE_TICKS) - 1;
    if (left)
        w0_set16(obj, FADE_TICKS, (int16_t)left);
    else
        obj_free(sys, obj);
}

static void spawn_fade(struct stage_play *sp, enum obj_list_id list, uint32_t id, int level, int step, int ticks)
{
    struct obj_node *n = stage_spawn(sp, list, fade_handler, id);
    if (n) {
        w0_set16(n, FADE_LEVEL, (int16_t)level);
        w0_set16(n, FADE_STEP, (int16_t)step);
        w0_set16(n, FADE_TICKS, (int16_t)ticks);
    }
}

/* ---- The fight's time ---- */

#define CLOCK_TICKS 0

/* func_060324F8 for a boss stage: the fight's start, and its end when the time is up. */
static void clock_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    int16_t left = (int16_t)(w0_s16(obj, CLOCK_TICKS) - 1);
    switch (obj->handler_id) {
    case 0x060324F8u:
        sfx_stop(2);
        sp->pl_obj->b.rot_y = 0;
        spawn_fade(sp, OBJ_LIST_CORE, 0x06032F74u, -256, 4, 64);
        obj->handler_id = 0x06032C18u;
        break;
    case 0x06032C18u:
        sp->cam.lead_yaw = sp->cam.yaw_offset = 0;
        w0_set16(obj, CLOCK_TICKS, 64);
        obj->handler_id = 0x06032C3Cu;
        break;
    case 0x06032C3Cu:
        w0_set16(obj, CLOCK_TICKS, left);
        if (!left) {
            sp->gs.pause_lock = 0;
            obj->handler_id = 0x06032C5Cu;
        }
        break;
    case 0x06032C5Cu:
        if (sp->gs.time_left > 0)
            break;
        spawn_fade(sp, OBJ_LIST_STAGE, 0x06033054u, -1, 2, 128);
        w0_set16(obj, CLOCK_TICKS, 130);
        obj->handler_id = 0x06032C98u;
        break;
    default:        /* 0x06032C98: the camera draws away as the picture goes white */
        if (left <= 0) {
            sp->boss.outcome = BOSS_LOST;
            break;
        }
        w0_set16(obj, CLOCK_TICKS, left);
        sp->cam.dist += 2;
        sp->cam.lead_yaw += 32;
    }
}

/* 0x0601BC58: the fight is won. */
#define WON_TICKS 4

static void won_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    if (!sp->gs.time_left)
        return;
    int16_t left = (int16_t)(w0_s16(obj, WON_TICKS) - 1);
    if (left > 0) {
        w0_set16(obj, WON_TICKS, left);
        sp->fog_near -= 8;
        if (sp->fog_near < 384)
            sp->fog_near = 384;
        return;
    }
    sp->boss.outcome = BOSS_WON;
}

void boss_defeated(struct stage_play *sp)
{
    spawn_fade(sp, OBJ_LIST_STAGE, 0x060330B4u, 256, -16, 16);
    struct obj_node *n = stage_spawn(sp, OBJ_LIST_STAGE, won_handler, 0x0601BC58u);
    if (n)
        w0_set16(n, WON_TICKS, 90);
    sp->gs.timer_freeze = 1;
}

/* ---- Drawing ---- */

void boss_light_begin(struct boss_light *l, struct stage_play *sp, int keep)
{
    l->keep = keep;
    l->next = 0;
    const int32_t *d = sp->light.dir[BOSS_LIGHT_SLOT];
    if (!keep)
        light_set_dir(&l->light, sp->light.ramp[BOSS_LIGHT_SLOT], d[0], d[1], d[2], UNIT, sp->cam.gbr_yaw, sp->cam.pitch);
}

void boss_light_at(struct boss_light *l, struct stage_play *sp, uint32_t vram)
{
    struct player_draw_target *t = sp->draw;
    l->next = vram;
    if (!l->keep && t->n_gouraud < 4) {
        t->gouraud[t->n_gouraud].start = t->gouraud[t->n_gouraud].end = vram;
        t->n_gouraud++;
    }
}

/* light_shade_model */
static void shade(struct boss_light *l, struct stage_play *sp, const uint8_t *h)
{
    static uint16_t colours[4 * 128];
    struct player_draw_target *t = sp->draw;
    unsigned points = be32(h + 4), polygons = be32(h + 12);
    const uint8_t *normals = gmem_at(&sp->mem, be32(h + 20), points * 12);
    const uint8_t *faces = gmem_at(&sp->mem, be32(h + 8), polygons * 8);
    if (!normals || !faces || polygons > 128)
        return;
    unsigned n = light_shade_model(&sp->ms, &l->light, normals, points, faces, polygons, colours);
    if (!t->vram || l->next + 2 * n > t->vram_size)
        return;
    uint8_t *to = t->vram + l->next;
    for (unsigned i = 0; i < n; i++) {
        to[2 * i] = (uint8_t)(colours[i] >> 8);
        to[2 * i + 1] = (uint8_t)colours[i];
    }
    l->next += 2 * n;
    if (t->n_gouraud)
        t->gouraud[t->n_gouraud - 1].end = l->next;
}

void boss_draw_part(struct stage_play *sp, const struct obj_node *obj, struct boss_light *l,
                    uint32_t model, const uint8_t *points)
{
    const uint8_t *h = gmem_at(&sp->mem, model, 24);
    if (!h)
        return;
    if (!l->keep)
        shade(l, sp, h);
    stage_draw_model_points(sp, model, obj->b.gouraud, points);
}

const uint8_t *boss_bent_points(struct stage_play *sp, uint32_t poses, unsigned count, int32_t at,
                                unsigned points, uint8_t *buf)
{
    unsigned i = (uint32_t)at >> 16;
    const uint8_t *list = gmem_at(&sp->mem, poses, 4 * count);
    if (!list || i >= count)
        return NULL;
    const uint8_t *from = gmem_at(&sp->mem, be32(list + 4 * i), 12 * points);
    const uint8_t *to = gmem_at(&sp->mem, be32(list + 4 * (i + 1 < count ? i + 1 : 0)), 12 * points);
    if (!from || !to)
        return NULL;
    for (unsigned k = 0; k < 12 * points; k += 4) {
        int32_t a = (int32_t)be32(from + k), b = (int32_t)be32(to + k);
        store_be32(buf + k, (uint32_t)(a + math_fxmul(b - a, at & 0xFFFF)));
    }
    return buf;
}

int boss_in_view(const struct stage_play *sp, int32_t radius)
{
    const struct mtx34 *m = mtx_top_const(&sp->ms);
    int32_t x = m->m[0][3], y = m->m[1][3], z = m->m[2][3];
    if (z >= sp->far_clip + radius || z < 32 * UNIT - radius)
        return 0;
    int32_t r = math_fxmul(0x11E39, radius), half = z >> 1;
    int32_t wide = math_fxmul(0x16000, half) + r, high = half + r;
    return x <= wide && x >= -wide && y <= high && y >= -high;
}

/* ---- Sounds ---- */

void boss_sound_near(struct stage_play *sp, const struct obj_node *obj, unsigned ctl, unsigned bank,
                     unsigned song, unsigned voice, int ticks, int reach, int volume)
{
    const struct obj_body *pl = &sp->pl_obj->b, *b = &obj->b;
    int32_t dx = (int16_t)((b->x - pl->x) >> 16), dy = (int16_t)((b->y - pl->y) >> 16), dz = (int16_t)((b->z - pl->z) >> 16);
    int away = (int)math_sqrt((uint32_t)(dx * dx + dy * dy + dz * dz)) - reach;
    if (away >= 1024 || sp->gs.demo_mode < 0)
        return;
    volume -= away > 0 ? away >> 3 : 0;
    struct near_voice *v = &sp->boss.voice[voice];
    if (!v->ticks || v->from != obj) {
        if (v->ticks && volume <= v->volume)
            return;
        v->ticks = (int16_t)ticks;
        v->from = obj;
        sfx_play(ctl, bank, song);
    }
    v->volume = (uint8_t)(volume < 0 ? 0 : volume);
}

/* snd_voice_mgr_task (0x0600E8BC) */
static void voices_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play *sp = user;
    for (int i = 0; i < NEAR_VOICES; i++) {
        struct near_voice *v = &sp->boss.voice[i];
        if (v->ticks && !--v->ticks)
            v->from = NULL;
    }
}

void boss_music(struct stage_play *sp, unsigned track)
{
    sp->boss.cd_track = (uint8_t)track;
}

/* ---- What a boss leaves behind ---- */

void boss_spawn_remains(struct stage_play *sp, const struct obj_node *from)
{
    (void)from;
    sp->boss.ideya_out = 0;
}

/* ---- The stage ---- */

/* The sky's object (0x060C3E1C in stage 1's program), of which only the lights are here. */
static void sky_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play *sp = user;
    if (!sp->boss.lights_on) {
        sp->boss.lights_on = 1;
        return;
    }
    uint8_t preset = type_of(sp->gs.stage)->light;
    light_request(&sp->light, 0, preset, 50);
    light_request(&sp->light, BOSS_LIGHT_SLOT, preset, 50);
}

void boss_enter(struct stage_play *sp)
{
    const struct boss_type *t = type_of(sp->gs.stage);
    sp->path.prg_buf = sp->nights;
    sp->path.prg_size = sp->nights_size;
    sp->path.prg_base = NIGHTS_BASE;
    sp->path.course_list_addr = be32(sp->nights + (COURSE_LISTS - NIGHTS_BASE) + sp->gs.stage * 4u);
    sp->far_clip = t->far_clip;
    sp->fog_near = t->fog_near;
    sp->fog_scale = t->fog_scale;
    sp->fog_r = t->fog_r;
    sp->fog_g = t->fog_g;
    sp->fog_b = t->fog_b;
}

void boss_start_objects(struct stage_play *sp)
{
    stage_spawn(sp, OBJ_LIST_MANAGER, voices_handler, 0x0600E8BCu);
    stage_spawn(sp, OBJ_LIST_MANAGER, sky_handler, 0x060C3E1Cu);
    type_of(sp->gs.stage)->init(sp);
    stage_spawn(sp, OBJ_LIST_MANAGER, clock_handler, 0x060324F8u);
}

/* lbl_0602E6E4: NiGHTS from the start, on the boss's own course. */
void boss_start_player(struct stage_play *sp)
{
    struct obj_node *pl = sp->pl_obj;
    int32_t y = pl->b.y;
    pl->b.work0[6] = pl->b.work0[7] = 0;
    sp->pl.mode = PLAYER_MODE_FLIGHT;
    pl->b.course = 0;
    pl->b.course_pos = 0x1000 * UNIT;
    pl->b.y = 0x0100 * UNIT;
    sp->cam.track_y += pl->b.y - y;
    sp->cam.dist = 0x00DA;      /* what the loading's frames leave; camera_out_handler goes on from it */
    sp->pl.flags |= PLAYER_MOVE_LOCK | PLAYER_INPUT_LOCK;
}

void boss_loaded(struct stage_play *sp)
{
    struct obj_body *pl = &sp->pl_obj->b;
    pl->work0[6] = pl->work0[7] = 0;
    sp->pl.mode = PLAYER_MODE_FLIGHT;
    sp->pl.flags &= (uint8_t)~(PLAYER_MOVE_LOCK | PLAYER_INPUT_LOCK);
    sp->pl.anim.motion_req = 54;
    sp->pl.vel_extra = sp->pl.grav_y = sp->pl.thrust = sp->pl.inertia = 0;
    sp->cam.yaw_offset = 0;
    sp->cam.ctrl_flags |= 8;
    sp->dualized = -1;
    for (int i = 0; i < 3; i++)
        sp->colour_offset[i] = -255;    /* black, until clock_handler's fade */
    spawn_camera_out(sp);
}

int boss_bind(struct stage_play *sp, struct obj_node *obj)
{
    const struct boss_type *t = type_of(sp->gs.stage);
    return t && t->bind(sp, obj);
}
