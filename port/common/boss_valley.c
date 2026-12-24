/* Gillwing, the boss of stage 1 (PRG1M.BIN), and its cave's plants. Its body is a chain of
 * segments that follows the head. NiGHTS throws the head off, which costs it two of its 21
 * segments, or cuts off everything up to a segment that a paraloop catches; the next one
 * becomes a new head. */
#include <stdlib.h>
#include <string.h>

#include "be.h"
#include "boss_internal.h"
#include "sfx.h"
#include "sfx_near.h"

#define UNIT 65536

/* Game data by address. */
#define ANIMATIONS      0x060C0BACu
#define HIT_RADII       0x060C0FF0u     /* a byte a segment */
#define HEAD_SHAPE      0x060C3A50u     /* the two parts of the head that a segment grows into: */
#define JAW_SHAPE       0x060C3A70u     /* {model, buffer, -, count, poses...} */
#define SEGMENT_MODELS  0x060C3A90u     /* -1 for the head, which has many */
#define COLOURS         0x060C3D3Cu     /* seven palettes, which a hit lights up */
#define COLOURS_VRAM    9440u           /* their colour tables / 8 */
#define JOINT_PLACES    0x0608B0A4u     /* each joint's place on the one before it */
#define STILL_POSE      0x0027D68Cu     /* the first animation's list of poses */
#define SHAPE_BUFFERS   0x060F30F8u     /* boss_play.shapes */
#define HEAD_MODEL      0x06086B40u
#define JAW_MODEL       0x06087458u

#define BODY_JOINT      15              /* segment i > 0 is joint 15 + i */
#define HEAD_SHADING    0xC870u         /* Gouraud tables in VDP1 VRAM: the first segment's */
#define BODY_SHADING    0xCE08u         /* and the others' */
#define HEALTH          21
#define FLOOR           (0x03A0 * UNIT) /* heights grow downward */
#define PIECE_FLOOR     (0x03C0 * UNIT)
#define CLOUD_TOP       (0x0410 * UNIT) /* what is lower isn't seen */
#define STUNNED_TICKS   130
#define DYING_TICKS     960
#define BURST_TICKS     200             /* before the end, when what it leaves bursts */

enum { ANIM_FLY, ANIM_DIVE, ANIM_HEADLESS, ANIM_CUT, ANIM_DEAD };
enum { HURTS_HEAD_ON = 1, CUTS = 2, HURTS = 4, BITES = 8 };
enum { SEGMENT_NONE = -1, SEGMENT_HEAD = 0 };

/* The pieces that come off. */
#define PIECE_TICKS 0
#define PIECE_MODEL 2
#define PIECE_SCALE 4

static struct gillwing *gillwing(struct stage_play *sp)
{
    return &sp->boss.u.gillwing;
}

static void flying(struct obj_sys *sys, struct obj_node *obj, void *user);
static void beheaded(struct obj_sys *sys, struct obj_node *obj, void *user);
static void cut_short(struct obj_sys *sys, struct obj_node *obj, void *user);
static void recovering(struct obj_sys *sys, struct obj_node *obj, void *user);
static void dying(struct obj_sys *sys, struct obj_node *obj, void *user);
static void piece_handler(struct obj_sys *sys, struct obj_node *obj, void *user);

static void become(struct obj_node *obj, obj_handler_fn handler, uint32_t id)
{
    obj->handler = handler;
    obj->handler_id = id;
}

/* ---- Moving ---- */

/* f_060C09B6: on along the course, as it points. */
static void move(struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    int32_t sn, cs;
    math_sincos_fx(b->rot_z, &sn, &cs);
    b->course_pos += math_fxmul(b->vx, cs);
    b->y += math_fxmul(b->vx, sn);
    b->y = b->y < 0 ? 0 : b->y > FLOOR ? FLOOR : b->y;
}

/* f_060C09FC */
static void pitch_toward_dive(struct obj_node *obj, const struct gillwing *g)
{
    math_angle_step_toward(&obj->b.rot_z, (int16_t)g->dive, 128);
}

/* Falling, and off the ground again at half the speed; but with the sound of it
 * (f_060C060C) the speed is lost: the game's register for it now holds the wait. */
static void fall(struct obj_node *obj, struct gillwing *g, int32_t gravity, int sounds)
{
    struct obj_body *b = &obj->b;
    b->vy += gravity;
    b->y += b->vy;
    if (b->y < FLOOR)
        return;
    b->y = FLOOR;
    b->vy = -b->vy >> 1;
    if (sounds) {
        if (!g->bounce_wait) {
            g->bounce_wait = 30;
            sfx_play(4, 2, 1);
        }
        b->vy = g->bounce_wait;
    }
}

/* What is heard of it: the bite, and its flight, from farther off in a dive. */
static const struct near_sound bite_sound = { .range = 0x300, .ticks = 1, .loudest = 127, .voice = 1,
                                              .ctl = 5, .bank = 2, .song = 0 };
static const struct near_sound flight_sound[2] = {
    { .range = 0x100, .ticks = 60, .loudest = 115, .voice = 2, .ctl = 6, .bank = 2, .song = 6 },
    { .range = 0x200, .ticks = 60, .loudest = 115, .voice = 2, .ctl = 6, .bank = 2, .song = 6 },
};

/* f_060C0B1C: the head's angles go down the body with a delay of 7 ticks a segment. */
static void animate(struct stage_play *sp, struct obj_node *obj)
{
    struct gillwing *g = gillwing(sp);
    int16_t angle = obj->b.rot_z;
    g->bend[1] = (int16_t)-obj->b.rot_y;
    g->bend[2] = angle;
    g->past_pitch[g->past_at++] = angle;
    if (!sp->gs.freeze) {
        uint8_t at = g->past_at;
        for (int joint = GILLWING_JOINTS - 19; joint < GILLWING_JOINTS; joint++) {
            at -= 7;
            int16_t was = g->past_pitch[at];
            int32_t sn, cs;
            g->bend[3 * joint + 2] = (int16_t)(was - angle);
            angle = was;
            math_sincos(angle, &sn, &cs);
            g->bend[3 * joint + 1] = (int16_t)(-(abs((int16_t)cs) >> 4) - 128);
        }
    }
    if (g->health > 0 && g->anim.playing <= ANIM_DIVE && g->anim.at >> 16 == 24)
        sfx_near(sp, &obj->b, &bite_sound);
    joint_anim_step(&g->anim, sp, obj, ANIMATIONS);
    for (int i = 0; i < GILLWING_JOINTS * 3; i++)
        g->pose[i] = (int16_t)(g->anim.pose[i] + g->bend[i]);
}

/* ---- Its shape ---- */

/* On to a joint: its place on the last one, then its angles. */
static void to_joint(struct stage_play *sp, const uint8_t *places, const int16_t *pose, unsigned joint)
{
    const uint8_t *p = places + 12 * joint;
    pose += 3 * joint;
    mtx_translate(&sp->ms, (int32_t)be32(p), (int32_t)be32(p + 4), (int32_t)be32(p + 8));
    mtx_rot_y(&sp->ms, pose[1]);
    mtx_rot_z(&sp->ms, pose[2]);
    mtx_rot_x(&sp->ms, pose[0]);
}

static void to_body(struct stage_play *sp, const struct obj_body *b)
{
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_rot_z(&sp->ms, INT16_MIN);
}

static const uint8_t *joint_places(const struct stage_play *sp)
{
    return gmem_at(&sp->mem, JOINT_PLACES, GILLWING_JOINTS * 12);
}

/* f_060C117C */
static void place_segments(struct stage_play *sp, const struct obj_node *obj)
{
    struct gillwing *g = gillwing(sp);
    const uint8_t *places = joint_places(sp);
    if (!places)
        return;
    mtx_push_identity(&sp->ms);
    to_body(sp, &obj->b);
    mtx_rot_y(&sp->ms, (int16_t)-obj->b.work16);
    mtx_rot_x(&sp->ms, obj->b.rot_x);
    for (unsigned i = 0; i < GILLWING_SEGMENTS; i++) {
        to_joint(sp, places, g->pose, i ? BODY_JOINT + i : 0);
        const struct mtx34 *m = mtx_top(&sp->ms);
        g->place[i] = (struct vec3){ m->m[0][3], m->m[1][3], m->m[2][3] };
    }
    mtx_pop(&sp->ms);
}

/* f_060C1910 */
static void hide_under_clouds(struct gillwing *g)
{
    for (int i = 0; i < GILLWING_SEGMENTS; i++)
        g->shown[i] = g->segment[i] < 0 || g->place[i].y >= CLOUD_TOP ? SEGMENT_NONE : g->segment[i];
}

/* The points of a part of the head, between a segment's shape and its own; NULL when
 * they are the model's. */
static const uint8_t *head_points(struct stage_play *sp, uint32_t row, int32_t shape)
{
    const uint8_t *r = gmem_at(&sp->mem, row, 16);
    const uint8_t *model = r ? gmem_at(&sp->mem, be32(r), 8) : NULL;
    if (!model || shape == UNIT)
        return NULL;
    return boss_bent_points(sp, row + 16, be32(r + 12), shape, be32(model + 4),
                            sp->boss.shapes + (be32(r + 4) - SHAPE_BUFFERS) + 12);
}

/* f_060C26A0, f_060C32E8: the head, whose fins grow with it. */
static void draw_head(struct stage_play *sp, const struct obj_node *obj, struct boss_light *l,
                      const uint8_t *places, const int16_t *pose, int32_t fins)
{
    static const struct { uint32_t model; uint8_t first; } part[16] = {
        { 0, 0 }, { JAW_MODEL, 1 },
        { 0x060876E0, 1 }, { 0x06087878, 0 }, { 0x06087A28, 0 }, { 0x06087CB0, 1 }, { 0x06087E48, 0 }, { 0x06087FF8, 0 },
        { 0x06088160, 1 }, { 0x06088268, 0 }, { 0x060883D0, 1 }, { 0x060884D8, 0 },
        { 0x06088640, 1 }, { 0x06088748, 0 }, { 0x060888B0, 1 }, { 0x060889B8, 0 },
    };
    int32_t shape = gillwing(sp)->head_shape;
    boss_draw_part(sp, obj, l, HEAD_MODEL, head_points(sp, HEAD_SHAPE, shape));
    mtx_push(&sp->ms);
    for (int j = 1; j < 16; j++) {
        if (part[j].first) {
            mtx_pop(&sp->ms);
            mtx_push(&sp->ms);
            if (j > 1 && fins != UNIT)
                mtx_scale(&sp->ms, fins, fins, fins);
        }
        const uint8_t *p = places + 12 * j;
        const int16_t *a = pose + 3 * j;
        mtx_translate(&sp->ms, (int32_t)be32(p), (int32_t)be32(p + 4), (int32_t)be32(p + 8));
        mtx_rot_z(&sp->ms, a[2]);
        mtx_rot_y(&sp->ms, a[1]);
        mtx_rot_x(&sp->ms, a[0]);
        boss_draw_part(sp, obj, l, part[j].model, j == 1 ? head_points(sp, JAW_SHAPE, shape) : NULL);
    }
    mtx_pop(&sp->ms);
}

static uint32_t segment_model(const struct stage_play *sp, int segment)
{
    const uint8_t *m = stage_mem(sp, SEGMENT_MODELS + 4 * (uint32_t)segment, 4);
    return m ? be32(m) : 0;
}

/* f_060C19DE */
static void draw(struct stage_play *sp, struct obj_node *obj)
{
    struct gillwing *g = gillwing(sp);
    if (g->bounce_wait)
        g->bounce_wait--;
    if (!stage_drawing(sp))
        return;
    const uint8_t *places = joint_places(sp);
    if (!places)
        return;
    struct boss_light l;
    boss_light_begin(&l, sp, g->keep_light);
    g->keep_light = 0;
    boss_light_at(&l, sp, HEAD_SHADING);
    mtx_push(&sp->ms);
    to_body(sp, &obj->b);
    mtx_rot_y(&sp->ms, (int16_t)-obj->b.work16);
    mtx_rot_x(&sp->ms, obj->b.rot_x);
    for (unsigned i = 0; i < GILLWING_SEGMENTS; i++) {
        to_joint(sp, places, g->pose, i ? BODY_JOINT + i : 0);
        if (i == 1)
            boss_light_at(&l, sp, BODY_SHADING);
        if (g->shown[i] == SEGMENT_NONE || (!i && g->stunned))
            continue;
        if (g->shown[i] == SEGMENT_HEAD)
            draw_head(sp, obj, &l, places, g->pose, g->head_shape);
        else
            boss_draw_part(sp, obj, &l, segment_model(sp, g->shown[i]), NULL);
    }
    mtx_pop(&sp->ms);
}

/* f_060C3B98: its colours light up after a hit, faster the weaker it is. */
static void flash(struct stage_play *sp)
{
    struct gillwing *g = gillwing(sp);
    if (!g->flashes)
        return;
    int32_t phase = g->flash_phase + (44 - g->health) * 64;
    if (phase < 0) {        /* it wrapped the tick before */
        g->flashes--;
        phase = 0;
    }
    g->flash_phase = (int16_t)phase;
    int32_t sn, cs;
    math_sincos(g->flash_phase, &sn, &cs);
    int add = (int16_t)sn * 96 >> 16;
    const uint8_t *from = stage_mem(sp, COLOURS, GILLWING_COLOURS * 2);
    if (!from)
        return;
    for (unsigned p = 0; p < GILLWING_COLOURS / 16; p++) {
        uint16_t lit[16];
        for (unsigned i = 0; i < 16; i++, from += 2) {
            int c = be16(from), r = (c & 31) + add, gr = (c >> 5 & 31) + add, b = (c >> 10 & 31) + add;
            lit[i] = (uint16_t)((unsigned)(b > 31 ? 31 : b) << 10 | (unsigned)(gr > 31 ? 31 : gr) << 5 | (unsigned)(r > 31 ? 31 : r));
        }
        tex_set_colours(&sp->tex, (uint16_t)(COLOURS_VRAM + 32 * p), lit);
    }
}

/* ---- Losing pieces ---- */

/* A piece of it, falling; the last one is followed by the camera (f_060C30B0). */
static struct obj_node *spawn_piece(struct stage_play *sp, const struct obj_node *obj, const struct vec3 *at,
                                    int segment, uint32_t id)
{
    struct obj_node *n = stage_spawn(sp, OBJ_LIST_STAGE, piece_handler, gillwing(sp)->health > 0 ? id : 0x060C30B0u);
    if (!n)
        return NULL;
    n->b.x = at->x;
    n->b.y = at->y;
    n->b.z = at->z;
    n->b.course_pos = obj->b.course_pos;
    n->b.rot_x = obj->b.rot_x;
    n->b.rot_y = obj->b.rot_y;
    n->b.rot_z = obj->b.rot_z;
    n->b.work16 = obj->b.work16;
    n->b.gouraud = obj->b.gouraud;
    w0_set16(n, PIECE_TICKS, 127);
    w0_set16(n, PIECE_MODEL, (int16_t)segment);
    w0_set32(n, PIECE_SCALE, UNIT);
    n->b.work0[9] = 0xFF;       /* keeps its light */
    return n;
}

/* The first n segments are gone, and it is stunned. */
static void lose_segments(struct obj_node *obj, struct gillwing *g, int n, int animation)
{
    obj->b.x = g->place[n].x;
    obj->b.y = g->place[n].y;
    obj->b.z = g->place[n].z;
    memmove(g->segment, g->segment + n, (size_t)(GILLWING_SEGMENTS - n) * sizeof g->segment[0]);
    for (int i = GILLWING_SEGMENTS - n; i < GILLWING_SEGMENTS; i++)
        g->segment[i] = SEGMENT_NONE;
    g->stunned = STUNNED_TICKS;
    g->anim.wanted = (int16_t)animation;
}

/* f_060C1006: NiGHTS threw its head off. */
static void lose_head(struct stage_play *sp, struct obj_node *obj)
{
    struct gillwing *g = gillwing(sp);
    const struct obj_body *pl = &sp->pl_obj->b;
    g->flashes = 1;
    g->flash_phase = 0;
    g->health -= 2;
    struct obj_node *head = spawn_piece(sp, obj, &(struct vec3){ obj->b.x, obj->b.y, obj->b.z }, SEGMENT_HEAD, 0x060C2E18u);
    if (head) {
        int32_t sn, cs;
        math_sincos_fx((int16_t)-pl->rot_y, &sn, &cs);
        head->b.vx = math_fxmul(cs, -2 * pl->vx);
        head->b.vy = -2 * pl->vy;
        head->b.vz = math_fxmul(sn, -2 * pl->vx);
    }
    obj->b.vx = -pl->vx >> 1;
    obj->b.vy = -pl->vy >> 1;
    lose_segments(obj, g, 2, ANIM_HEADLESS);
    sfx_play(7, 2, stage_math_rand(sp) & 1 ? 9 : 10);
    sp->score.links = 2;
    sp->score.link_time = 60;
    become(obj, beheaded, 0x060C0500u);
}

/* The segments up to the one a paraloop holds fly out of it. */
static void cut(struct stage_play *sp, struct obj_node *obj, int last)
{
    struct gillwing *g = gillwing(sp);
    const struct obj_body *lp = &sp->paraloop->b;
    for (int i = last; i >= 0; i--) {
        g->health--;
        struct obj_node *n = spawn_piece(sp, obj, &g->place[i], g->segment[i], 0x060C2F64u);
        if (n) {
            n->b.vx = (n->b.x - lp->x) >> 3;
            n->b.vy = (n->b.y - lp->y) >> 3;
            n->b.vz = (n->b.z - lp->z) >> 3;
        }
        g->segment[i] = SEGMENT_NONE;
    }
}

/* f_060C0C60: the head bites, or is grabbed; the body hurts, or is cut. */
static void collide(struct stage_play *sp, struct obj_node *obj)
{
    struct gillwing *g = gillwing(sp);
    struct obj_body *pl = &sp->pl_obj->b, *b = &obj->b;
    if (g->attacks & HURTS_HEAD_ON) {
        int in_mouth = 0;
        if (g->attacks & BITES) {
            int32_t sn, cs;
            math_sincos_fx(b->rot_y, &sn, &cs);
            int32_t ahead = math_fxmul(cs, pl->x - b->x) - math_fxmul(sn, pl->z - b->z);
            int16_t a = (int16_t)(math_atan2(ahead, pl->y - b->y) - b->rot_z);
            in_mouth = a >= -0x2000 && a < -0x0C00;
        }
        if (in_mouth) {
            if (stage_obj_near_player(sp, b->x, b->y, b->z, 112 * UNIT) >= 0 && boss_can_hurt(sp)) {
                pl->vx = b->vx * 8;
                pl->vy = 0;
                player_be_hurt(sp);
            }
        } else {
            touch_add(&sp->touch, obj, 144, TOUCH_RIDE | TOUCH_DASH_GRAB);
            if (b->draw_flags & 4) {        /* thrown */
                b->draw_flags &= (uint8_t)~4;
                lose_head(sp, obj);
                return;
            }
        }
    }
    place_segments(sp, obj);
    const uint8_t *radii = stage_mem(sp, HIT_RADII, GILLWING_SEGMENTS);
    int lost = -1;
    for (int i = GILLWING_SEGMENTS - 1; radii && i >= 0; i--) {
        if (g->segment[i] < 0)
            continue;
        const struct vec3 *p = &g->place[i];
        int held = g->segment[i] == SEGMENT_HEAD && (b->draw_flags & 2);
        int radius = held ? 0 : g->stunned ? 36 : radii[i];
        if (!held && (g->attacks & HURTS) && stage_obj_near_player(sp, p->x, p->y, p->z, radius * UNIT) >= 0 &&
            boss_can_hurt(sp)) {
            pl->vx = -pl->vx * 2;
            pl->vy = -8 * UNIT;
            player_be_hurt(sp);
        }
        if ((g->attacks & CUTS) && boss_in_paraloop(sp, p, radius)) {
            lost = i + 1;
            cut(sp, obj, i);
            break;
        }
    }
    sp->score.links = (int16_t)lost;
    sp->score.link_time = 60;
    if (g->health <= 0) {
        g->dying = DYING_TICKS;
        boss_defeated(sp);
        sfx_play(7, 2, 11);
        become(obj, dying, 0x060C0934u);
    } else if (lost >= 0) {
        g->flashes = (uint8_t)lost;
        g->flash_phase = 0;
        b->vx = 0;
        b->vy = -8 * UNIT;
        lose_segments(obj, g, lost, ANIM_CUT);
        sfx_play(7, 2, 8);
        become(obj, cut_short, 0x060C0790u);
    }
}

/* ---- What it does ---- */

/* 0x060C0334: over NiGHTS when behind it, and down through its height when ahead. */
static void flying(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct gillwing *g = gillwing(sp);
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    flash(sp);
    if (!sp->gs.freeze) {
        b->y += UNIT / 2;
        uint16_t bearing = (uint16_t)(math_atan2(b->x - pl->x, b->z - pl->z) + pl->rot_y);
        g->dive_to = bearing >= 0x4000 ? 0x0320 * UNIT : 0x01C0 * UNIT;
        g->dive = ((g->dive_to - b->y) >> 16) * 48;
        g->anim.speed = g->dive > UNIT ? 0 : UNIT - g->dive;
        pitch_toward_dive(obj, g);
        if (g->anim.ended) {
            int next = g->dive > 0 ? ANIM_DIVE : ANIM_FLY;
            if (next == ANIM_DIVE && g->anim.wanted != ANIM_DIVE) {
                sfx_play(7, 2, 7);
                if (!g->music_on) {
                    g->music_on = 1;
                    boss_music(sp, 8);
                }
            }
            g->anim.wanted = (int16_t)next;
            if (--g->mouth < 0)
                g->mouth = (int8_t)(2 + (b->course_pos >> 2 & 3));
        }
        if (g->mouth >= 4)
            g->anim.speed *= 2;
        b->vx = boss_approach(b->vx, 5 * UNIT, 0x2000);
        move(obj);
    }
    path_place_obj(&sp->path, obj);
    sfx_near(sp, &obj->b, &flight_sound[g->dive > 0]);
    animate(sp, obj);
    if (!sp->gs.freeze) {
        g->attacks = HURTS_HEAD_ON | CUTS | HURTS | (g->anim.wanted == ANIM_DIVE ? BITES : 0);
        collide(sp, obj);
        hide_under_clouds(g);
    }
    draw(sp, obj);
}

/* The end of a stunned tick. */
static void show(struct stage_play *sp, struct obj_node *obj, uint8_t attacks)
{
    struct gillwing *g = gillwing(sp);
    animate(sp, obj);
    g->attacks = attacks;
    collide(sp, obj);
    hide_under_clouds(g);
}

/* One tick less stunned; at the end a new head starts to grow. */
static int still_stunned(struct gillwing *g)
{
    if (--g->stunned)
        return 1;
    g->segment[0] = SEGMENT_HEAD;
    g->regrow = 0x800;
    g->head_shape = 0;
    return 0;
}

/* f_060C0500 */
static void beheaded(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct gillwing *g = gillwing(sp);
    if (!still_stunned(g)) {
        sfx_play(4, 2, 3);
        become(obj, recovering, 0x060C0878u);
        recovering(sys, obj, user);
        return;
    }
    flash(sp);
    obj->b.vx = boss_approach(obj->b.vx, 0x14000, 0x2000);
    g->anim.speed = 0xC000;
    g->dive = 0;
    fall(obj, g, 0x6000, 1);
    pitch_toward_dive(obj, g);
    path_place_obj(&sp->path, obj);
    show(sp, obj, HURTS);
    g->keep_light = 1;
    draw(sp, obj);
}

/* f_060C0790: cut by a paraloop, it turns over and over. */
static void cut_short(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct gillwing *g = gillwing(sp);
    if (!still_stunned(g)) {
        become(obj, recovering, 0x060C0878u);
        recovering(sys, obj, user);
        return;
    }
    flash(sp);
    obj->b.vx = boss_approach(obj->b.vx, 0x28000, 0x2000);
    g->anim.speed = 0xC000;
    fall(obj, g, 0x4000, 1);
    obj->b.rot_z -= 576;
    path_place_obj(&sp->path, obj);
    show(sp, obj, HURTS);
    g->keep_light = 1;
    draw(sp, obj);
}

/* .L060C0878: its new head grows. */
static void recovering(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct gillwing *g = gillwing(sp);
    if (g->regrow >= 0x8000)
        become(obj, flying, 0x060C0334u);
    flash(sp);
    obj->b.vx = boss_approach(obj->b.vx, 0x28000, 0x2000);
    g->anim.speed = 0x18000;
    g->dive = 0;
    fall(obj, g, 0x4000, 0);
    pitch_toward_dive(obj, g);
    move(obj);
    path_place_obj(&sp->path, obj);
    if (g->regrow < 0x8000)     /* f_060C0A54 */
        g->regrow += 0x200;
    int32_t sn, cs;
    math_sincos((int16_t)g->regrow, &sn, &cs);
    g->head_shape = 0x8000 - 2 * cs;
    show(sp, obj, CUTS | HURTS);
    draw(sp, obj);
}

/* f_060C0934: only its pieces are left. */
static void dying(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play *sp = user;
    struct gillwing *g = gillwing(sp);
    if (g->dying <= 0)
        return;
    if (--g->dying == BURST_TICKS)
        sp->boss.ideya_out = 1;
    flash(sp);
}

/* ---- The pieces ---- */

static void draw_piece(struct stage_play *sp, struct obj_node *obj, int spin)
{
    const uint8_t *places = joint_places(sp);
    const uint8_t *still = gmem_at(&sp->mem, STILL_POSE, 4);
    const uint8_t *angles = still ? gmem_at(&sp->mem, be32(still), GILLWING_JOINTS * 6) : NULL;
    int16_t pose[GILLWING_JOINTS * 3];
    if (!places || !angles)
        return;
    for (int i = 0; i < 16 * 3; i++)
        pose[i] = (int16_t)be16(angles + 2 * i);
    struct boss_light l;
    boss_light_begin(&l, sp, 1);
    mtx_push(&sp->ms);
    to_body(sp, &obj->b);
    obj->b.rot_z += (int16_t)spin;
    mtx_rot_z(&sp->ms, obj->b.rot_z);
    mtx_rot_y(&sp->ms, (int16_t)-(obj->b.rot_y + obj->b.work16));
    mtx_rot_x(&sp->ms, obj->b.rot_x);
    to_joint(sp, places, pose, 0);
    int segment = w0_s16(obj, PIECE_MODEL);
    if (segment == SEGMENT_HEAD) {
        int32_t scale = w0_s32(obj, PIECE_SCALE);
        mtx_scale(&sp->ms, scale, scale, scale);
        draw_head(sp, obj, &l, places, pose, UNIT);
    } else {
        boss_draw_part(sp, obj, &l, segment_model(sp, segment), NULL);
    }
    mtx_pop(&sp->ms);
}

static void piece_falls(struct obj_body *b, int32_t gravity)
{
    b->vy += gravity;
    b->y += b->vy;
    if (b->y >= PIECE_FLOOR) {
        b->y = PIECE_FLOOR;
        b->vy = -b->vy >> 1;
    }
}

/* a + pull * (v - a): the game takes the product's high word for its low one too. */
static int32_t drawn_in(int32_t v, int32_t a, int32_t pull)
{
    uint32_t high = (uint32_t)math_mul_hi(v - a, pull);
    return a + (int32_t)(high << 16 | high >> 16);
}

/* 0x060C30F8: the last piece goes round toward the middle, shrinks, and leaves the Ideya. */
static void last_piece_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    b->course_pos += b->vx;
    piece_falls(b, 0x4000);
    path_place_obj(&sp->path, obj);
    b->x = drawn_in(b->x, 0x1000 * UNIT, b->work68);
    b->z = drawn_in(b->z, 0x1200 * UNIT, b->work68);
    b->work68 -= 0xC0;
    if (b->work68 < 0) {
        b->work68 = 0;
        int32_t scale = w0_s32(obj, PIECE_SCALE) - 0x400;
        if (scale < 0) {
            boss_spawn_remains(sp, obj);
            obj_free(sys, obj);
            return;
        }
        w0_set32(obj, PIECE_SCALE, scale);
    }
    if (stage_drawing(sp))
        draw_piece(sp, obj, 0x400);
}

/* f_060C2E18: a head thrown off; f_060C2F64: a segment cut off. */
static void piece_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (obj->handler_id == 0x060C30B0u) {
        sp->boss.target = obj;
        gillwing(sp)->anim.wanted = ANIM_DEAD;
        gillwing(sp)->anim.speed = UNIT;
        b->vx = sp->pl_obj->b.vx >= 0 ? 16 * UNIT : -16 * UNIT;
        b->work68 = UNIT;       /* how far out it still is */
        become(obj, last_piece_handler, 0x060C30F8u);
        return;
    }
    int left = w0_s16(obj, PIECE_TICKS) - 1;
    if (!left) {
        obj_free(sys, obj);
        return;
    }
    w0_set16(obj, PIECE_TICKS, (int16_t)left);
    if (left <= 30)
        w0_set32(obj, PIECE_SCALE, w0_s32(obj, PIECE_SCALE) - 0x400);
    b->x += b->vx;
    piece_falls(b, obj->handler_id == 0x060C2E18u ? 0x8000 : 0x2000);
    b->z += b->vz;
    if (stage_drawing(sp))
        draw_piece(sp, obj, 0x200);
}

/* 0x060C022C: its first tick */
static void init_handler(struct obj_sys *sys, struct obj_node *n, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct gillwing *g = gillwing(sp);
    become(n, flying, 0x060C0334u);
    sp->boss.target = n;
    n->b.gouraud = 0x190E;
    n->b.course_pos = 0x09B9 * UNIT;
    n->b.x = n->b.z = 0x1000 * UNIT;
    n->b.y = 0x0100 * UNIT;
    g->dive_to = 0x0300 * UNIT;
    g->regrow = 0xC000;
    g->head_shape = UNIT;
    g->health = HEALTH;
    for (int i = 0; i < GILLWING_SEGMENTS; i++)
        g->segment[i] = (int16_t)i;
}

static void init(struct stage_play *sp)
{
    stage_spawn(sp, OBJ_LIST_MANAGER, init_handler, 0x060C022Cu);
}

/* ---- The cave ---- */

/* The plants that sway: the row of poses each uses and how near its middle must be to the
 * picture; two also turn. */
static const struct plant { uint32_t init, row; int16_t radius; uint8_t turns; } plants[] = {
    { 0x060C45A0, 0x060C502C, 0x200, 0 }, { 0x060C464C, 0x060C504C, 0x100, 0 }, { 0x060C46F8, 0x060C508C, 0x080, 0 },
    { 0x060C47A0, 0x060C50AC, 0x100, 0 }, { 0x060C4848, 0x060C50E8, 0x100, 0 }, { 0x060C48F0, 0x060C5110, 0x100, 0 },
    { 0x060C4998, 0x060C5128, 0x100, 0 }, { 0x060C4A40, 0x060C5140, 0x100, 0 }, { 0x060C4AE8, 0x060C5158, 0x100, 0 },
    { 0x060C4B90, 0x060C5178, 0x100, 0 }, { 0x060C4C38, 0x060C5194, 0x100, 0 }, { 0x060C4CE0, 0x060C51B0, 0x100, 0 },
    { 0x060C4D88, 0x060C51CC, 0x100, 1 }, { 0x060C4E38, 0x060C51E4, 0x100, 1 },
};

/* All plants of a sort share one shape, which the first of them drawn in a tick bends. */
static void plant_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj) || !stage_drawing(sp))
        return;
    const struct plant *p = plants;
    while (p->init != obj->handler_id)
        p++;
    const uint8_t *row = stage_mem(sp, p->row, 16);
    const uint8_t *model = row ? gmem_at(&sp->mem, be32(row), 8) : NULL;
    if (!model)
        return;
    uint32_t count = be32(row + 12), at = b->gfx + be32(row + 8);
    if (at >= count << 16)
        at %= count << 16;
    b->gfx = at;
    uint8_t *shape = sp->boss.shapes + (be32(row + 4) - SHAPE_BUFFERS);
    if (be32(shape) != sp->gs.tick_count) {
        store_be32(shape, sp->gs.tick_count);
        boss_bent_points(sp, p->row + 16, count, (int32_t)at, be32(model + 4), shape + 12);
    }
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    if (boss_in_view(sp, p->radius * UNIT)) {
        int32_t scale = w0_s16(obj, 4) * 256;
        mtx_scale(&sp->ms, scale, scale, scale);
        if (p->turns)
            b->rot_y = (int16_t)(b->rot_y + w0_s16(obj, 2));
        mtx_rot_y(&sp->ms, b->rot_y);
        stage_draw_model_points(sp, be32(row), b->gouraud, shape + 12);
    }
    mtx_pop(&sp->ms);
}

static int bind(struct stage_play *sp, struct obj_node *obj)
{
    (void)sp;
    for (unsigned i = 0; i < sizeof plants / sizeof plants[0]; i++)
        if (plants[i].init == obj->handler_id) {
            obj->handler = plant_handler;
            obj->b.gfx = obj->handler_id;       /* where in its row a plant starts: its type's first word */
            return 1;
        }
    if (obj->handler_id == 0x060C4F24u || obj->handler_id == 0x060C4FA8u) {
        obj->b.gfx = obj->handler_id == 0x060C4F24u ? 0x06099A8Cu : 0x06099AA0u;
        obj->handler = placed_model_handler;
        return 1;
    }
    return 0;
}

const struct boss_type gillwing_type = {
    .far_clip = 0x0600 * UNIT, .fog_near = 1024, .fog_scale = 1024,
    .light = 30,
    .init = init, .bind = bind,
};
