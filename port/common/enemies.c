/* The enemies of the six dreams: what they have in common, being caught in a paraloop or
 * dashed into (asm/game/0603C4C4.s), and the four found in several dreams. Those of one
 * dream are in dream_enemies.c. */
#include "enemies.h"

#include "be.h"
#include "sfx.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static void swooper_init(struct obj_sys *sys, struct obj_node *obj, void *user);
static void swooper_handler(struct obj_sys *sys, struct obj_node *obj, void *user);
static void grabber_init(struct obj_sys *sys, struct obj_node *obj, void *user);
static void grabber_handler(struct obj_sys *sys, struct obj_node *obj, void *user);
static void striker_init(struct obj_sys *sys, struct obj_node *obj, void *user);
static void striker_handler(struct obj_sys *sys, struct obj_node *obj, void *user);
static void chaser_init(struct obj_sys *sys, struct obj_node *obj, void *user);
static void chaser_handler(struct obj_sys *sys, struct obj_node *obj, void *user);
static void caught_handler(struct obj_sys *sys, struct obj_node *obj, void *user);

const struct enemy_kind enemy_kinds[] = {
    [SWOOP]   = {0x06A, 0x62A, 10, 9, 0x0F0, 0x04A, 0x00E, 24, 80, swooper_init, swooper_handler},
    [GRAB]    = {0x070, 0,      8, 5, 0x000, 0x24A, 0x00E, 20, 50, grabber_init, grabber_handler},
    [STRIKE]  = {0x074, 0x64C,  8, 7, 0x01C, 0x08A, -0x38, 56, 50, striker_init, striker_handler},
    [CHASE]   = {0x06A, 0x7FE,  8, 6, 0x0B0, 0x020, -0x12, 31, 50, chaser_init, chaser_handler},
    [HOVER]   = {0x070, 0xC84,  9, 6, 0x086, 0x264, 0x0F2, 24, 50, hover_init, hover_handler},
    [HOP]     = {0x080, 0,      3, 0, 0x000, 0x0B0, 0x084, 31, 80, hopper_init, hopper_handler},
    [CIRCLED] = {0x064, 0,      9, 2, 0x18A, 0x08C, 0x012, 111, 50, circled_init, circled_handler},
    [JUGGLE]  = {0x070, 0x7E4,  9, 3, 0x1C0, 0x0EC, 0x00E, 36, 50, juggler_init, juggler_handler},
    [LURE]    = {0x06E, 0xB66, 12, 8, 0xE00, 0x120, 0x016, 47, 50, lurer_init, lurer_handler},
    [DANGLE]  = {0x0B8, 0xD14,  5, 1, 0x01C, 0x0A0, 0x016, 24, 50, dangler_init, dangler_handler},
};

static const struct enemy_type enemies[6][3] = {
    {{0x9C60, 0x70AC, 0x9C3C, HOVER, 3, 0x1B02, 0},  {0x8A8E, 0x4A68, 0x8A50, SWOOP, 1, 0x1B01, 0x306},
     {0x9390, 0x62D4, 0x95C0, GRAB, 2, 0x1B00, 0}},
    {{0xD020, 0x8510, 0xD2B0, HOP, 3, 0x1B02, 0},    {0xBE40, 0x44E0, 0xBE18, SWOOP, 1, 0x1B01, 0},
     {0xC7AE, 0x610C, 0xC780, CHASE, 2, 0x1B00, 0}},
    {{0xC664, 0xA04C, 0xD190, CIRCLED, 3, 0x1B02, 0}, {0xB71C, 0x5F7C, 0xB6FC, STRIKE, 1, 0x1B00, 0},
     {0xBDDC, 0x8F38, 0xC00C, GRAB, 2, 0x1B01, 0x020}},
    {{0xC5A4, 0x6E04, 0xC584, STRIKE, 2, 0x1B00, 0}, {0xBC5E, 0x5418, 0xBC20, SWOOP, 1, 0x1B01, 0x306},
     {0xCCA8, 0xA0C0, 0xCC84, JUGGLE, 3, 0x1B02, 0}},
    {{0xB540, 0x4718, 0xB520, STRIKE, 0, 0x1B00, PLAIN_ENDS | 0x022}, {0xBC56, 0x7A94, 0xBC28, CHASE, 2, 0x1B01, PLAIN_ENDS | 0x048},
     {0xC542, 0x9CC4, 0xC4F4, LURE, 3, 0x1B02, PLAIN_ENDS | 0x08A}},
    {{0x8B4C, 0x4738, 0x8D7C, GRAB, 1, 0x1B00, 0},   {0x942E, 0x5AF8, 0x9400, CHASE, 2, 0x1B01, 0},
     {0x9CC4, 0x7CA4, 0x9CB0, DANGLE, 3, 0x1B02, 0}},
};

/* Frozen Bell's swooper begins with 22 bytes more. */
static int extra_code(const struct enemy_type *e) { return e->init == 0xBE40 ? 0x16 : 0; }

const struct enemy_type *enemy_type_for(unsigned stage, uint32_t handler)
{
    if (stage & 1u || stage / 2 >= COUNT(enemies))
        return NULL;
    uint32_t at = handler - PRG_OVERLAY_BASE;
    for (unsigned i = 0; i < COUNT(enemies[0]); i++) {
        const struct enemy_type *e = &enemies[stage / 2][i];
        const struct enemy_kind *k = &enemy_kinds[e->motion];
        uint32_t first = e->init + (uint32_t)extra_code(e);
        if (at == e->init || at == first + (uint32_t)k->tick || (k->caught && at == first + (uint32_t)k->caught))
            return e;
    }
    return NULL;
}

const struct enemy_type *enemy_type_of(const struct stage_play *sp, const struct obj_node *obj)
{
    return enemy_type_for(sp->gs.stage, obj->handler_id);
}

static uint32_t game_script(const struct stage_play *sp, const struct enemy_type *type, unsigned state)
{
    const uint8_t *at = type ? stage_mem(sp, PRG_OVERLAY_BASE + type->scripts + 4u * state, 4) : NULL;
    return at ? be32(at) : 0;
}

uint32_t enemy_script(const struct stage_play *sp, const struct enemy_type *type, unsigned state)
{
    if (type && sp->plain_enemies && type->plain >> state & 1)
        state = 0;
    return game_script(sp, type, state);
}

static uint32_t end_script(const struct stage_play *sp, const struct enemy_type *type, int from_caught)
{
    uint32_t caught = game_script(sp, type, enemy_kinds[type->motion].caught_script);
    return sp->plain_enemies && type->plain & PLAIN_ENDS ? caught : caught + (uint32_t)from_caught;
}

/* The scripts for the ends of an enemy, which follow the one for being caught. */
static uint32_t caught_script(const struct stage_play *sp, const struct enemy_type *type)
{
    /* the snowman's isn't in its table */
    return type->motion == HOP ? 0x060BA67A : enemy_script(sp, type, enemy_kinds[type->motion].caught_script);
}

static uint32_t tumble_script(const struct stage_play *sp, const struct enemy_type *type)
{
    return type->motion == HOP ? 0x060BA6B8 : end_script(sp, type, enemy_kinds[type->motion].tumble);
}

static uint32_t stunned_script(const struct stage_play *sp, const struct enemy_type *type)
{
    return type->motion == HOP ? 0x060BA68C : end_script(sp, type, enemy_kinds[type->motion].stunned);
}

static void script_textures(const struct stage_play *sp, uint32_t gfx, uint32_t script,
                            void (*upload)(const struct tex_entry *))
{
    for (unsigned i = 0; i < 256; i++) {
        const uint8_t *s = stage_mem(sp, script + 4u * i, 4);
        if (!s || (int16_t)be16(s) < 0)
            break;
        stage_sprite_frame(sp, gfx, be16(s), upload);
    }
}

void enemy_textures(const struct stage_play *sp, void (*upload)(const struct tex_entry *))
{
    if (sp->gs.stage & 1u || sp->gs.stage / 2 >= COUNT(enemies))
        return;
    for (unsigned i = 0; i < COUNT(enemies[0]); i++) {
        const struct enemy_type *e = &enemies[sp->gs.stage / 2][i];
        uint32_t gfx = PRG_OVERLAY_BASE + e->gfx;
        /* Nobody is prey while the Nightopians aren't ported, and the DSi's texture memory
         * hasn't room for what isn't drawn. */
        for (unsigned k = 0; k < enemy_kinds[e->motion].scripts; k++)
            if (!(enemy_kinds[e->motion].with_prey >> k & 1))
                script_textures(sp, gfx, enemy_script(sp, e, k), upload);
        script_textures(sp, gfx, caught_script(sp, e), upload);
        script_textures(sp, gfx, tumble_script(sp, e), upload);
        script_textures(sp, gfx, stunned_script(sp, e), upload);
        if (e->motion == SWOOP)         /* what it spits */
            stage_sprite_frame(sp, game_script(sp, e, enemy_kinds[SWOOP].caught_script) + 0x54, 0, upload);
        dream_enemy_textures(sp, e, upload);
    }
}

int enemy_bind(const struct stage_play *sp, struct obj_node *obj)
{
    const struct enemy_type *e = enemy_type_of(sp, obj);
    if (!e)
        return 0;
    obj->handler = enemy_kinds[e->motion].init;
    return 1;
}

/* ---- Beginning and ending ---- */

uint8_t enemy_take_mare(struct obj_node *obj)
{
    uint8_t mare = (uint16_t)obj->b.rot_z >> 12 & 3u;
    obj->b.rot_z = 0;
    return mare;
}

void enemy_begin(struct stage_play *sp, struct obj_node *obj)
{
    const struct enemy_type *e = enemy_type_of(sp, obj);
    const struct enemy_kind *k = &enemy_kinds[e->motion];
    obj->b.gfx = PRG_OVERLAY_BASE + e->gfx;
    obj->b.rot_x = 0x100;
    alife_add_enemy(sp, obj, e->species, k->senses, k->life);
    obj->handler = k->run;
    obj->handler_id = PRG_OVERLAY_BASE + e->init + (uint32_t)(k->tick + extra_code(e));
}

void enemy_free(struct stage_play *sp, struct obj_node *obj)
{
    alife_drop_enemy(sp, obj);
    obj_free(&sp->gs.objs, obj);
}

int enemy_left_behind(struct stage_play *sp, struct obj_node *obj)
{
    /* spawn_scan_slots only ever makes this -1 */
    if (!obj->spawn_slot || sp->spawn.slots[obj->spawn_slot - 1u].state != -128)
        return 0;
    sp->spawn.slots[obj->spawn_slot - 1u].state = SPAWN_ALIVE;
    return 1;
}

int enemy_not_now(struct stage_play *sp, struct obj_node *obj, int mare)
{
    if (sp->mare == mare)
        return 0;
    if (sp->mare > mare)
        enemy_free(sp, obj);
    return 1;
}

int enemy_far(const struct stage_play *sp, const struct obj_node *obj)
{
    const struct obj_body *pl = &sp->pl_obj->b;
    return !near_2d(obj->b.x - pl->x, obj->b.z - pl->z, 0x10000);
}

/* ---- Caught in a paraloop ----
 * While it spirals in, vx, vy and vz hold the loop's place in their high halves, and in the
 * low ones its yaw and the angles of where the enemy is round it; course_pos holds how far
 * out that is. */

static int32_t halves(int32_t high, int16_t low)
{
    return (int32_t)(((uint32_t)high & 0xFFFF0000u) | (uint16_t)low);
}

/* 0x0603C4E2 */
void enemy_spiral_start(struct obj_body *b, const struct obj_body *loop)
{
    int32_t sn, cs;
    math_sincos(loop->rot_y, &sn, &cs);
    int32_t dx = (b->x - loop->x) * 4, dz = (b->z - loop->z) * 4;
    int x = math_mul_hi(cs, dx) - math_mul_hi(sn, dz);
    int y = (b->y - loop->y) >> 16;
    int z = math_mul_hi(cs, dz) + math_mul_hi(sn, dx);
    uint32_t r2 = (uint32_t)(x * x + y * y);
    b->vx = halves(loop->x, loop->rot_y);
    b->vy = halves(loop->y, math_atan2(x, y));
    b->vz = halves(loop->z, math_atan2((int32_t)math_sqrt(r2), z));
    b->work68 = (int16_t)loop->color < 0 ? 0x800 * 65536 : -0x800 * 65536;
    b->course_pos = (int32_t)(math_sqrt(r2 + (uint32_t)(z * z)) << 18);
    b->work76 = b->course_pos >> 6;
    b->work72 = b->rot_x * 1024;
}

/* 0x0603C594: 0 at the middle, after 64 ticks. */
int enemy_spiral_step(struct obj_body *b)
{
    int32_t radius = b->course_pos - b->work76;
    if (radius < 0)
        return 0;
    b->course_pos = radius;
    int spin = b->work68 >> 16;
    int32_t sn, cs;
    math_sincos((int16_t)b->vz, &sn, &cs);
    int32_t z = math_mul_hi(sn, radius) * 65536;
    int32_t r = math_mul_hi(cs, radius) * 4;
    b->rot_z = (int16_t)(b->rot_z + spin);
    b->vy = halves(b->vy, (int16_t)(b->vy + spin));
    math_sincos((int16_t)b->vy, &sn, &cs);
    int32_t x = cs * r;
    b->y = halves(b->vy, 0) + sn * r;
    math_sincos((int16_t)-b->vx, &sn, &cs);
    b->x = halves(b->vx, 0) + math_fxmul(cs * 4, x) - math_fxmul(sn * 4, z);
    b->z = halves(b->vz, 0) + math_fxmul(cs * 4, z) + math_fxmul(sn * 4, x);
    int32_t scale = halves(b->rot_x * 65536, (int16_t)b->work68) - b->work72;
    if (scale < 0)
        scale = 0;
    b->rot_x = (int16_t)(scale >> 16);
    b->work68 = halves(b->work68, (int16_t)scale);
    return 1;
}

int enemy_loop(struct stage_play *sp, struct obj_node *obj)
{
    if (stage_paraloop_hit(sp, obj, 20) < 0)
        return 0;
    const struct enemy_type *e = enemy_type_of(sp, obj);
    const struct enemy_kind *k = &enemy_kinds[e->motion];
    obj->b.draw_flags = 0;
    alife_drop_enemy(sp, obj);
    obj->b.rot_x = 0x100;
    sfx_play(3, 1, 47);                     /* 0x0603C4D4 */
    enemy_spiral_start(&obj->b, &sp->paraloop->b);
    sp->live.enemies++;
    if (k->caught) {
        obj->handler = caught_handler;
        obj->handler_id = PRG_OVERLAY_BASE + e->init + (uint32_t)(k->caught + extra_code(e));
    }
    return 1;
}

int enemy_spiral(struct stage_play *sp, struct obj_node *obj)
{
    if (enemy_spiral_step(&obj->b))
        return 1;
    score_add(sp, 200, 1);
    obj_free(&sp->gs.objs, obj);
    return 0;
}

static void caught_draw(struct stage_play *sp, struct obj_node *obj)
{
    spr_anim_step(sp, obj, caught_script(sp, enemy_type_of(sp, obj)));
    stage_draw_billboard(sp, &obj->b);
}

static void swooper_draw(struct stage_play *sp, struct obj_node *obj);

/* PRG3P 0x060BBD68 and its like. */
static void caught_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    if (!enemy_spiral(sp, obj))
        return;
    if (enemy_type_of(sp, obj)->motion == SWOOP)
        swooper_draw(sp, obj);
    else
        caught_draw(sp, obj);
}

/* ---- Dashed into ---- */

#define TUMBLE_LEVEL 11     /* obj+11: ticks until it begins to fall */
#define TUMBLE_WAY   12     /* obj+12: which way it went off, by its sign */

/* 0x0603C9F4: the ground, or the ceiling, where a tumbling enemy hits it, as the way (dx, dy)
 * it slopes; 0 if it hits neither. */
static int tumble_hits(const struct stage_play *sp, const struct obj_body *b, int32_t *dx, int32_t *dy)
{
    int32_t sn, cs, top[2], floor[2];
    math_sincos(b->rot_y, &sn, &cs);
    for (int i = 0; i < 2; i++) {
        int side = i ? 48 : -48;
        ground_height(&sp->ground, b->x + side * cs, b->z - side * sn, b->y, &top[i], &floor[i]);
    }
    int32_t low = b->y + UNITS(16), high = b->y - UNITS(16);
    int in_floor = floor[0] <= low || floor[1] <= low;
    int in_top = top[0] >= high || top[1] >= high;
    if (!in_floor && !in_top)
        return 0;
    /* going down it looks for the ground first, going up for the ceiling */
    int ground = b->vy >= 0 ? in_floor : !in_top;
    *dx = ground ? UNITS(24) : UNITS(-24);
    *dy = ground ? floor[1] - floor[0] : top[0] - top[1];
    return 1;
}

/* 0x0603CA88: lies there, stunned, until the player has gone. */
static void stunned_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (enemy_far(sp, obj)) {
        stage_mark_consumed(sp, obj);
        obj_free(sys, obj);
        return;
    }
    if (sp->gs.draw_pass) {
        spr_anim_step(sp, obj, (uint32_t)obj->b.work64);
        stage_draw_billboard(sp, &obj->b);
    }
}

/* Bounces off the slope (dx, dy) there. 1 if it stays there. */
static int tumble_bounce(struct stage_play *sp, struct obj_node *obj, int32_t dx, int32_t dy)
{
    struct obj_body *b = &obj->b;
    int16_t slope = math_atan2(dx, dy), way = math_atan2(b->vx, b->vy);
    int against = (int16_t)(way - slope);
    if (against <= 0)
        return 0;
    b->course_pos -= b->vx >> 1;
    b->y -= b->vy >> 1;
    int32_t sn, cs;
    math_sincos((int16_t)(2 * slope - way), &sn, &cs);
    uint32_t speed = math_dist2d((int16_t)(b->vx >> 8), (int16_t)(b->vy >> 8), 0, 0);
    /* the steeper it hits, the more it loses: up to a quarter */
    if (against >= 0x4000)
        against = 0x8000 - against;
    speed -= speed * ((uint32_t)against >> 1) >> 16;
    b->vx = math_fxmul((int32_t)(speed << 10), cs);
    b->vy = math_fxmul((int32_t)(speed << 10), sn);
    path_place_obj(&sp->path, obj);
    if (dx > 0 && speed <= 0x80) {
        b->work64 = b->work68;
        b->anim_index = b->anim_timer = 0;
        b->rot_z = 0;
        b->gouraud = 0x1B04;
        if ((int8_t)b->work0[TUMBLE_WAY] < 0)
            b->draw_flags |= FLIPPED;
        alife_drop_enemy(sp, obj);
        obj->handler = stunned_handler;
        obj->handler_id = 0x0603CA88;
        return 1;
    }
    if (speed >= 0x280) {
        const struct obj_body *pl = &sp->pl_obj->b;
        if (math_mul_hi(pl->x - b->x, pl->x - b->x) + math_mul_hi(pl->z - b->z, pl->z - b->z) <= 0x40000)
            sfx_play(3, 1, 24);             /* 0x0603C96A, 0x0603C98A: in turn, both the same */
    }
    return 0;
}

/* 0x0603C79C: flies off, straight for a second and then falling, and bounces about. */
static void tumble_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (b->work0[TUMBLE_LEVEL]) {
        b->work0[TUMBLE_LEVEL]--;
    } else {
        b->vy += 0x2000;
        b->vx -= b->vx >> 8;
        b->vy -= b->vy >> 8;
    }
    b->course_pos += b->vx;
    b->y += b->vy;
    path_place_obj(&sp->path, obj);
    int32_t dx, dy;
    if (tumble_hits(sp, b, &dx, &dy)) {
        b->work0[13] = (uint8_t)(dx >> 16);
        if (tumble_bounce(sp, obj, dx, dy)) {
            stunned_handler(sys, obj, sp);
            return;
        }
    }
    alife_follow(sp, obj);
    b->rot_z = (int16_t)(b->rot_z + ((int8_t)b->work0[TUMBLE_WAY] >= 0 ? 0x500 : -0x500));
    spr_anim_step(sp, obj, (uint32_t)b->work64);
    if (sp->gs.draw_pass)
        stage_draw_billboard(sp, b);
}

/* 0x0603C724, 0x0603C732 */
void enemy_knock(struct obj_sys *sys, struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    const struct enemy_type *e = enemy_type_of(sp, obj);
    b->gouraud = e->gouraud;
    b->work64 = (int32_t)tumble_script(sp, e);
    b->work68 = (int32_t)stunned_script(sp, e);
    score_add(sp, 200, 1);
    sfx_play(3, 1, 48);                     /* 0x0603C74A */
    b->anim_index = b->anim_timer = 0;
    b->draw_flags &= (uint8_t)~(HELD | DASHED | FLIPPED);
    b->vx = (b->vx >> 1) + (b->vx >> 2);
    b->vy = (b->vy >> 1) + (b->vy >> 2);
    b->work0[TUMBLE_WAY] = (uint8_t)((uint32_t)b->vx >> 24);
    b->work0[TUMBLE_LEVEL] = 60;
    struct alife *a = alife_of(sp, obj);
    if (a)
        a->state = -1;
    sp->live.enemies++;
    obj->handler = tumble_handler;
    obj->handler_id = 0x0603C79C;
    tumble_handler(sys, obj, sp);
}

/* ---- The player ---- */

int enemy_may_hurt(const struct stage_play *sp)
{
    const struct obj_node *pl = sp->pl_obj;
    return !((uint32_t)pl->b.work64 >> 24) && !pl->b.work0[6] && !player_is_hurt(sp) &&
           (int8_t)sp->pl.hit_cooldown <= 0;
}

void enemy_throw_back(struct stage_play *sp, int32_t speed)
{
    struct obj_body *pl = &sp->pl_obj->b;
    pl->vx = pl->vx > 0 ? -speed : speed;
    pl->vy = pl->vy > 0 ? -speed : speed;
    player_be_hurt(sp);
}

int32_t enemy_player_dist(const struct stage_play *sp, const struct obj_node *obj)
{
    const struct obj_body *pl = &sp->pl_obj->b;
    return path_dist(&sp->path, obj->b.course, obj->b.course_pos, pl->course, pl->course_pos);
}

/* ---- The Nightopians ---- */

int enemy_has_prey(const struct alife *a)
{
    return a && a->contact & ALIFE_TOUCHES && a->contact & ALIFE_TOUCHES_PIAN;
}

int enemy_sees_prey(const struct alife *a)
{
    return a && a->contact & ALIFE_SEES && a->contact & ALIFE_SEES_PIAN;
}

int enemy_hungry(const struct alife *a)
{
    return a && a->life != a->max_life;
}

int enemy_eat(struct obj_node *obj, struct alife *a, int ticks_left)
{
    obj->b.draw_flags = (uint8_t)((obj->b.draw_flags & ~FLIPPED) | (a->contact & ALIFE_TOUCHED_AHEAD ? FLIPPED : 0));
    if (ticks_left >= 0)
        return EATING;
    if (a->life + 10 > a->max_life) {
        a->life = a->max_life;
        return FULL;
    }
    a->life = (int8_t)(a->life + 10);
    return EATEN;
}

/* ---- States and places ---- */

void enemy_state(struct obj_node *obj, unsigned state, int ticks)
{
    obj->b.work0[4] = (uint8_t)(4u * state);
    obj->b.anim_index = obj->b.anim_timer = 0;
    w0_set16(obj, 6, (int16_t)ticks);
}

int enemy_count_down(struct obj_node *obj)
{
    int left = w0_s16(obj, 6) - 1;
    w0_set16(obj, 6, (int16_t)left);
    return left;
}

int enemy_keep_clear(const struct stage_play *sp, struct obj_node *obj, int32_t *y, int32_t clearance)
{
    int32_t top, floor;
    ground_height(&sp->ground, obj->b.x, obj->b.z, obj->b.y, &top, &floor);
    if (*y > floor - clearance) {
        *y = floor - clearance;
        return 1;
    }
    if (*y < top + clearance) {
        *y = top + clearance;
        return -1;
    }
    return 0;
}

void enemy_draw_unscaled(struct stage_play *sp, struct obj_body *b)
{
    if (!stage_drawing(sp))
        return;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    stage_draw_billboard_unscaled(sp, b);
    mtx_pop(&sp->ms);
}

void enemy_place_and_draw(struct stage_play *sp, struct obj_node *obj, int32_t clearance)
{
    struct obj_body *b = &obj->b;
    if (!sp->gs.draw_pass)
        return;
    b->draw_flags = (uint8_t)((b->draw_flags & ~FLIPPED) | (b->vx >= 0 ? FLIPPED : 0));
    path_place_obj(&sp->path, obj);
    enemy_keep_clear(sp, obj, &b->y, clearance);
    alife_follow(sp, obj);
    enemy_draw_unscaled(sp, b);
}

int32_t enemy_ref(const struct stage_play *sp, const struct obj_node *obj)
{
    return obj ? obj_index(&sp->gs.objs, obj) + 1 : 0;
}

struct obj_node *enemy_deref(struct stage_play *sp, int32_t ref)
{
    return ref > 0 && ref <= OBJ_POOL_COUNT ? &sp->gs.objs.pool[ref - 1] : NULL;
}

/* ---- Striker (PRG3P 0x060BB71C, PRG4P 0x060BC5A4, PRG5P 0x060BB540) ---- */

#define STRIKE_FACE 5       /* obj+5: 1 or -1 */
#define STRIKE_MARE 10
enum strike_state { FLOATING, SWING, STRIKE_HUNT, STRIKE_EAT, STRIKE_FED, TURNING, APPROACH, STRIKE_HELD };

static void striker_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct obj_body *b = &obj->b;
    b->work0[STRIKE_MARE] = enemy_take_mare(obj);
    b->gouraud = 0x1B04;
    b->work0[STRIKE_FACE] = 0xFF;
    b->vy = 0x8000;
    enemy_state(obj, FLOATING, 180);
    enemy_begin(user, obj);
}

static void striker_float(struct stage_play *sp, struct obj_node *obj, const struct alife *a)
{
    struct obj_body *b = &obj->b;
    if (enemy_count_down(obj) <= 0) {
        if (enemy_has_prey(a)) {
            enemy_state(obj, STRIKE_EAT, 120);
            return;
        }
        if (enemy_hungry(a) && enemy_sees_prey(a)) {
            enemy_state(obj, STRIKE_HUNT, 180);
            return;
        }
        if (!sp->pl_obj->b.work0[6]) {
            if ((enemy_player_dist(sp, obj) ^ (int8_t)b->work0[STRIKE_FACE]) <= 0)
                enemy_state(obj, TURNING, 35);
            else if (stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(200)) >= 0)
                enemy_state(obj, APPROACH, 30);
        }
    }
    b->y += b->vy;
    w0_set16(obj, 8, (int16_t)(w0_s16(obj, 8) + 127));
    int32_t sn, cs;
    math_sincos(w0_s16(obj, 8), &sn, &cs);
    b->course_pos += sn * 4;
    b->rot_z = (int16_t)(b->rot_z - (b->rot_z >> 4));
}

static void striker_hunt(struct obj_node *obj, const struct alife *a)
{
    struct obj_body *b = &obj->b;
    if (enemy_count_down(obj) < 0) {
        enemy_state(obj, FLOATING, 180);
        return;
    }
    if (enemy_has_prey(a)) {
        enemy_state(obj, STRIKE_EAT, 120);
        return;
    }
    if (!enemy_sees_prey(a)) {
        enemy_state(obj, FLOATING, 180);
        return;
    }
    int ahead = a->contact & ALIFE_SEEN_AHEAD;
    b->y += a->seen->y > b->y ? 0x10000 : -0x10000;
    b->course_pos += ahead ? 0x10000 : -0x10000;
    int face = (int8_t)b->work0[STRIKE_FACE];
    if (w0_s16(obj, 6) > 162 && (ahead ? face <= 0 : face >= 0))
        enemy_state(obj, TURNING, 35);
}

static void striker_swing(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    if (enemy_count_down(obj) <= 0)
        enemy_state(obj, FLOATING, 45);
    int left = w0_s16(obj, 6), face = (int8_t)b->work0[STRIKE_FACE];
    if (left > 19 || (enemy_player_dist(sp, obj) ^ face) <= 0)
        return;
    /* it swings from above to below itself */
    if ((pl->y - b->y > 0) != (left <= 14))
        return;
    if (stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(88)) < 0 || !enemy_may_hurt(sp))
        return;
    pl->vx = face * 0x40000;
    pl->vy = (int32_t)((uint32_t)-pl->vy * 4u);
    player_be_hurt(sp);
}

static void striker_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    if (enemy_not_now(sp, obj, b->work0[STRIKE_MARE]))
        return;
    if (enemy_left_behind(sp, obj)) {
        enemy_free(sp, obj);
        return;
    }
    if (enemy_far(sp, obj))
        return;
    if (!sp->gs.freeze) {
        if (enemy_loop(sp, obj)) {
            caught_draw(sp, obj);
            return;
        }
        if (b->draw_flags & DASHED) {
            enemy_knock(sys, sp, obj);
            return;
        }
        if (b->draw_flags & HELD && enemy_state_of(obj) != STRIKE_HELD)
            enemy_state(obj, STRIKE_HELD, 180);
        touch_add(&sp->touch, obj, 48, 0x100);
        struct alife *a = alife_of(sp, obj);
        switch (enemy_state_of(obj)) {
        case FLOATING:
            striker_float(sp, obj, a);
            break;
        case SWING:
            striker_swing(sp, obj);
            break;
        case STRIKE_HUNT:
            striker_hunt(obj, a);
            break;
        case STRIKE_EAT: {
            int ate = enemy_eat(obj, a, enemy_count_down(obj));
            if (ate != EATING)
                enemy_state(obj, ate == FULL ? STRIKE_FED : FLOATING, ate == FULL ? 120 : 180);
            break;
        }
        case STRIKE_FED:
            if (enemy_count_down(obj) < 0)
                enemy_state(obj, FLOATING, 180);
            break;
        case TURNING:
            if (enemy_count_down(obj) <= 0) {
                b->draw_flags ^= FLIPPED;
                b->work0[STRIKE_FACE] = (uint8_t)-b->work0[STRIKE_FACE];
                enemy_state(obj, FLOATING, 180);
            }
            break;
        case APPROACH:
            if (enemy_count_down(obj) <= 0) {
                enemy_state(obj, SWING, 39);
                sfx_play(3, 3, 1);          /* PRG3P 0x060BBB5A */
            }
            b->course_pos += enemy_player_dist(sp, obj) > 0 ? 0xE000 : -0xE000;
            b->y += pl->y - b->y > 0 ? 0xA000 : -0xA000;
            break;
        case STRIKE_HELD:
            if (enemy_count_down(obj) < 0) {
                b->work0[STRIKE_FACE] = 0xFF;
                b->vy = 0x8000;
                enemy_state(obj, FLOATING, 180);
            }
            break;
        }
    }
    spr_anim_step(sp, obj, enemy_script(sp, enemy_type_of(sp, obj), enemy_state_of(obj)));
    if (!sp->gs.draw_pass)
        return;
    path_place_obj(&sp->path, obj);
    if (enemy_keep_clear(sp, obj, &b->y, UNITS(80)))
        b->vy = -b->vy;
    alife_follow(sp, obj);
    enemy_draw_unscaled(sp, b);
}

/* ---- Chaser (PRG2P 0x060BC7AE, PRG5P 0x060BBC56, PRG6P 0x060B942E) ---- */

#define CHASE_WAVE  5       /* obj+5: 0-27, how far it is through its wave */
#define CHASE_PUSH  8       /* obj+8: which way its drift is speeding up */
#define CHASE_MARE  10
enum chase_state { DRIFT, PURSUIT, CHARGE, SPIN, CHASE_EAT, CHASE_FED, CHASE_HELD, CHASE_HUNT };

static void chase_state(struct obj_node *obj, enum chase_state state, int ticks)
{
    enemy_state(obj, state, ticks);
    obj->b.work0[CHASE_WAVE] = 0;
}

static void chase_drift(struct obj_node *obj, int ticks)
{
    obj->b.vx = 0;
    w0_set16(obj, CHASE_PUSH, 12);
    chase_state(obj, DRIFT, ticks);
}

static void chaser_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    obj->b.work0[CHASE_MARE] = enemy_take_mare(obj);
    obj->b.gouraud = 0x1B04;
    enemy_state(obj, DRIFT, 0);
    obj->b.vx = 0;
    w0_set16(obj, CHASE_PUSH, 12);
    enemy_begin(user, obj);
}

/* A step along the wave: how much faster or slower along the course, and how far down. */
static int chase_wave(const struct stage_play *sp, struct obj_node *obj, int *down)
{
    uint8_t *at = &obj->b.work0[CHASE_WAVE];
    const int8_t *wave = (const int8_t *)stage_mem(sp, PRG_OVERLAY_BASE + enemy_type_of(sp, obj)->init - 14, 14);
    if (++*at == 28)
        *at = 0;
    *down = wave ? wave[7 + *at / 4] : 0;
    return wave ? wave[*at / 4] : 0;
}

static void chaser_drift(struct stage_play *sp, struct obj_node *obj, const struct alife *a)
{
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    if (enemy_has_prey(a))
        chase_state(obj, CHASE_EAT, 120);
    if (enemy_count_down(obj) < 0) {
        w0_set16(obj, 6, 0);
        if (enemy_hungry(a) && enemy_sees_prey(a))
            chase_state(obj, CHASE_HUNT, 300);
        int32_t d = enemy_player_dist(sp, obj);
        if (d <= UNITS(200) && d >= -UNITS(200) && !pl->work0[6] &&
            (pl->vx > 0x20000 || pl->vx < -0x20000) && (pl->vx ^ d) < 0) {
            int32_t vx = pl->vx - (pl->vx >> 2);
            b->vz = d;
            b->vx = vx + (vx >= 0 ? 0x20000 : -0x20000);
            b->vy = 0;
            chase_state(obj, PURSUIT, 180);
            return;
        }
    }
    int down, wave = chase_wave(sp, obj, &down);
    b->vx += w0_s16(obj, CHASE_PUSH) * 256;
    b->course_pos += b->vx + (int16_t)(b->vx >> 10) * wave;
    if (b->vx > 0x20000 || b->vx < -0x20000)
        w0_set16(obj, CHASE_PUSH, (int16_t)-w0_s16(obj, CHASE_PUSH));
    b->y += down * 0x800;
}

static void chaser_pursue(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    if (enemy_count_down(obj) < 0)
        chase_state(obj, CHARGE, 30);
    if (w0_s16(obj, 6) <= 90 && b->vx <= 0x20000 && b->vx >= -0x20000)
        chase_state(obj, CHARGE, 30);
    int32_t d = enemy_player_dist(sp, obj);
    if (d > UNITS(1024) || d < -UNITS(1024)) {
        chase_drift(obj, 120);
        return;
    }
    if ((b->vz ^ d) < 0)
        chase_state(obj, CHARGE, 30);
    b->vz = d;
    int down, wave = chase_wave(sp, obj, &down), left = w0_s16(obj, 6);
    if (!(left & 47))
        b->vx = (b->vx >> 1) + ((pl->vx - (pl->vx >> 2)) >> 1);
    b->course_pos += b->vx + (int16_t)(b->vx >> 10) * wave;
    if (!(left & 15)) {
        /* above or below the player, by an amount made of its object's address */
        uint32_t addr = 0x060D0010u + 96u * (uint32_t)obj_index(&sp->gs.objs, obj);
        int16_t odd = (int16_t)((addr & 0xFF00u) | (addr >> 16 & 0xFFu));
        int32_t off = UNITS(100) + odd * 128;
        b->vy = (pl->y + (b->y > pl->y ? off : -off) - b->y) >> 5;
    }
    b->y += b->vy + down * 0x1000;
}

static void chaser_charge(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    int32_t d = enemy_player_dist(sp, obj);
    if (d > UNITS(500) || d < -UNITS(500))
        chase_drift(obj, 0);
    if (enemy_count_down(obj) < 0) {
        chase_state(obj, SPIN, 120);
        sfx_play(3, 3, 4);                  /* PRG6P 0x060B99DE */
    }
    int32_t was = b->vx;
    b->vx -= b->vx >> 5;
    if ((was ^ b->vx) & 3)
        b->rot_z = (int16_t)(b->rot_z + (b->vx > 0 ? 0x80 : -0x80));
    b->course_pos += b->vx;
}

static void chaser_spin(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    b->rot_z = 0;
    int32_t d = enemy_player_dist(sp, obj);
    if (d > UNITS(500) || d < -UNITS(500))
        chase_drift(obj, 0);
    if (enemy_count_down(obj) < 0)
        chase_drift(obj, 120);
    if (stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(50)) >= 0 && enemy_may_hurt(sp)) {
        enemy_throw_back(sp, 0x50000);
        w0_set16(obj, 6, 24);
    }
    if (!(w0_s16(obj, 6) & 15))
        sfx_play(3, 3, 4);                  /* PRG6P 0x060B9B00 */
}

static void chaser_hunt(struct obj_node *obj, const struct alife *a)
{
    struct obj_body *b = &obj->b;
    if (enemy_count_down(obj) < 0) {
        chase_state(obj, DRIFT, 120);
    } else if (enemy_has_prey(a)) {
        chase_state(obj, CHASE_EAT, 120);
    } else if (!enemy_sees_prey(a)) {
        chase_state(obj, DRIFT, 120);
    } else {
        int ahead = a->contact & ALIFE_SEEN_AHEAD;
        b->y += a->seen->y > b->y ? 0x30000 : -0x30000;
        b->course_pos += ahead ? 0x30000 : -0x30000;
        b->draw_flags = (uint8_t)((b->draw_flags & ~FLIPPED) | (ahead ? FLIPPED : 0));
    }
}

static void chaser_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (enemy_not_now(sp, obj, b->work0[CHASE_MARE]))
        return;
    if (enemy_left_behind(sp, obj)) {
        enemy_free(sp, obj);
        return;
    }
    if (!sp->gs.freeze) {
        if (enemy_loop(sp, obj)) {
            caught_draw(sp, obj);
            return;
        }
        if (b->draw_flags & DASHED) {
            enemy_knock(sys, sp, obj);
            return;
        }
        if (b->draw_flags & HELD && enemy_state_of(obj) != CHASE_HELD)
            chase_state(obj, CHASE_HELD, 180);
        touch_add(&sp->touch, obj, 40, 0x100);
        struct alife *a = alife_of(sp, obj);
        switch (enemy_state_of(obj)) {
        case DRIFT:
            chaser_drift(sp, obj, a);
            break;
        case PURSUIT:
            chaser_pursue(sp, obj);
            break;
        case CHARGE:
            chaser_charge(sp, obj);
            break;
        case SPIN:
            chaser_spin(sp, obj);
            break;
        case CHASE_EAT: {
            int ate = enemy_eat(obj, a, enemy_count_down(obj));
            if (ate != EATING)
                chase_state(obj, ate == FULL ? CHASE_FED : DRIFT, 120);
            break;
        }
        case CHASE_FED:
            if (enemy_count_down(obj) < 0)
                chase_state(obj, DRIFT, 120);
            break;
        case CHASE_HELD:
            if (enemy_count_down(obj) < 0) {
                b->rot_z = 0;
                chase_drift(obj, 120);
            }
            break;
        case CHASE_HUNT:
            chaser_hunt(obj, a);
            break;
        }
    }
    if (enemy_state_of(obj) == CHARGE)
        b->frame = 0;
    else
        spr_anim_step(sp, obj, enemy_script(sp, enemy_type_of(sp, obj), enemy_state_of(obj)));
    enemy_place_and_draw(sp, obj, UNITS(60));
}

/* ---- Swooper (PRG1P 0x060B8A8E, PRG2P 0x060BBE40, PRG4P 0x060BBC5E) ----
 * It flies along the course and back, up and down as it goes. Those of Frozen Bell hang
 * still until they see somebody. */

#define SWOOP_HEIGHT 4      /* obj+4: of its wave, in units */
#define SWOOP_MARE   5
#define SWOOP_STATE  6      /* obj+6: enum swoop_state, times four */
#define SWOOP_NEXT   7      /* obj+7: the state after this one, times four */
#define SWOOP_TIMER  8
#define SWOOP_PHASE  10
/* obj+16: the height it waves about; +64: how far it is from its place along the course, and
 * +68 the height of that; +72: which way it spits; +74: ticks until it may again; +76: how
 * high it waves where it waits, 0 for those that don't. */
enum swoop_state { PATROL, SWOOP_TURN, SPIT, SWOOP_HELD, SWOOP_HUNT, GO_BACK, GO_HOME, SWOOP_EAT, WAIT, SWOOP_CAUGHT };

static int32_t swoop_level(const struct obj_body *b) { return halves(b->work16 * 65536, (int16_t)b->color); }
static void swoop_set_level(struct obj_body *b, int32_t y)
{
    b->work16 = (int16_t)(y >> 16);
    b->color = (uint16_t)y;
}
static int swoop_rest(const struct obj_body *b) { return (int16_t)b->work72; }

static void swoop_state(struct obj_node *obj, enum swoop_state state)
{
    obj->b.work0[SWOOP_STATE] = (uint8_t)(4u * state);
    obj->b.anim_index = obj->b.anim_timer = 0;
}

static void swoop_turn(struct obj_node *obj, enum swoop_state next)
{
    swoop_state(obj, SWOOP_TURN);
    obj->b.work0[SWOOP_NEXT] = (uint8_t)(4u * next);
}

static void swooper_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    int waits = enemy_type_of(sp, obj)->init == 0xBE40;
    b->work0[SWOOP_HEIGHT] = waits ? 20 : 96;
    b->work0[SWOOP_STATE] = waits ? 4 * WAIT : 4 * PATROL;
    b->work76 = waits ? 32 << 24 : 0;
    b->work64 = b->work72 = 0;
    b->work68 = b->y;
    swoop_set_level(b, b->y);
    b->work0[SWOOP_MARE] = (uint8_t)((uint16_t)b->rot_z >> 12);
    b->rot_z = 0;
    enemy_begin(sp, obj);
    b->vx = -0x10000;
}

static void swooper_draw(struct stage_play *sp, struct obj_node *obj)
{
    if (sp->gs.draw_pass)
        stage_draw_billboard(sp, &obj->b);
    else
        spr_anim_step(sp, obj, enemy_script(sp, enemy_type_of(sp, obj),
                                            obj->handler == caught_handler ? SWOOP_CAUGHT : obj->b.work0[SWOOP_STATE] / 4u));
}

/* Along the course: further than 256 units from its place? */
static int swoop_along(struct obj_body *b, int32_t vx)
{
    b->course_pos += vx;
    b->work64 += vx;
    return b->work64 >= UNITS(256) || b->work64 <= -UNITS(256);
}

/* Back towards the height of its place. 1 once there. */
static int swoop_rise(struct obj_body *b)
{
    int32_t level = swoop_level(b);
    if (level == b->work68)
        return 1;
    swoop_set_level(b, level + (b->work68 > level ? 0x10000 : -0x10000));
    return 0;
}

/* Could it spit at the player? The way to them then. */
static int swoop_aim(const struct stage_play *sp, const struct obj_node *obj, int right, int16_t *way)
{
    const struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    int16_t a = math_atan2(pl->course_pos - b->course_pos, pl->y - b->y);
    *way = a;
    if (right)
        return a < 0x2000 && a >= -0x2000;
    return (uint16_t)a >= 0x6000 && (uint16_t)a < 0xA000;
}

static int swoop_may_spit(const struct stage_play *sp, const struct obj_node *obj)
{
    return !swoop_rest(&obj->b) && !sp->pl_obj->b.work0[6] && sp->mare == obj->b.work0[SWOOP_MARE];
}

static void swoop_spit(struct obj_node *obj, int16_t way, enum swoop_state next)
{
    obj->b.work72 = halves(way * 65536, (int16_t)obj->b.work72);
    swoop_state(obj, SPIT);
    obj->b.work0[SWOOP_NEXT] = (uint8_t)(4u * next);
}

/* PRG1P 0x060B910C, 0x060B9160: what it spits. */
#define SPIT_SPEED 0x280000

static void spit_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    if (!((uint32_t)pl->work64 >> 24)) {
        if (stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(16)) >= 0) {
            if (enemy_may_hurt(sp)) {
                pl->vx = b->vx;
                pl->vy = b->vy;
                player_be_hurt(sp);
            }
            obj_free(sys, obj);
            return;
        }
        if (stage_paraloop_hit(sp, obj, 20) >= 0) {
            obj_free(sys, obj);
            return;
        }
    }
    if (sp->gs.draw_pass) {
        stage_draw_billboard(sp, b);
        return;
    }
    if (b->draw_flags & OBJ_DRAW_CULLED) {
        obj_free(sys, obj);
        return;
    }
    b->course_pos += b->vx;
    b->y += b->vy;
    path_place_obj(&sp->path, obj);
}

static void spit_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    int32_t sn, cs;
    math_sincos(w0_s16(obj, 0), &sn, &cs);
    b->rot_x = 0x180;
    b->vy = math_fxmul(SPIT_SPEED, sn);
    b->vx = math_fxmul(SPIT_SPEED, cs);
    obj->handler = spit_handler;
    obj->handler_id += 0x54;
    path_place_obj(&sp->path, obj);
}

static void swooper_spit(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    int tick = w0_s16(obj, SWOOP_TIMER) + 1;
    w0_set16(obj, SWOOP_TIMER, (int16_t)tick);
    if (tick == 27 && stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(64)) < 0) {
        const struct enemy_type *e = enemy_type_of(sp, obj);
        sfx_play(3, 3, 0);                  /* PRG2P 0x060BC1B8 */
        struct obj_node *spit = stage_spawn(sp, OBJ_LIST_EFFECT, spit_init,
                                            PRG_OVERLAY_BASE + e->init + (uint32_t)(0x67E + extra_code(e)));
        if (!spit)
            return;
        spit->b.gfx = game_script(sp, e, enemy_kinds[SWOOP].caught_script) + 0x54;
        spit->b.course_pos = b->course_pos;
        spit->b.y = b->y;
        spit->b.course = b->course;
        w0_set16(spit, 0, (int16_t)(b->work72 >> 16));
    } else if (tick == 70) {
        b->work72 = halves(b->work72, 180);
        w0_set16(obj, SWOOP_TIMER, 0);
        b->work0[SWOOP_STATE] = b->work0[SWOOP_NEXT];
    }
}

/* What it does before the wave: 0 if it hangs still this tick instead. */
static int swooper_act(struct stage_play *sp, struct obj_node *obj, struct alife *a)
{
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    int16_t way;
    switch (b->work0[SWOOP_STATE] / 4) {
    case PATROL:
        if (swoop_along(b, b->vx)) {
            swoop_turn(obj, PATROL);
            break;
        }
        if (enemy_sees_prey(a) && (b->vx > 0) == (a->contact & ALIFE_SEEN_AHEAD)) {
            swoop_set_level(b, halves(b->y, 0));
            b->work0[SWOOP_HEIGHT] = 30;
            b->work0[SWOOP_PHASE] = 0;
            swoop_state(obj, SWOOP_HUNT);
            return 0;
        }
        if (swoop_may_spit(sp, obj) && (pl->course_pos > b->course_pos) == (b->vx >= 0) &&
            stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(200)) >= 0 && swoop_aim(sp, obj, b->vx >= 0, &way)) {
            swoop_spit(obj, way, PATROL);
            return 0;
        }
        break;
    case SWOOP_TURN:
        w0_set16(obj, SWOOP_TIMER, (int16_t)(w0_s16(obj, SWOOP_TIMER) + 1));
        if (w0_s16(obj, SWOOP_TIMER) == 20) {
            b->draw_flags ^= FLIPPED;
            b->vx = -b->vx;
            w0_set16(obj, SWOOP_TIMER, 0);
            b->anim_index = b->anim_timer = 0;
            b->work0[SWOOP_STATE] = b->work0[SWOOP_NEXT];
        }
        break;
    case SPIT:
        swooper_spit(sp, obj);
        return 0;
    case SWOOP_HELD:
        return 0;
    case SWOOP_HUNT:
        if (a && a->contact & ALIFE_TOUCHES) {
            swoop_state(obj, SWOOP_EAT);
        } else if (enemy_sees_prey(a) && (b->vx > 0) == (a->contact & ALIFE_SEEN_AHEAD)) {
            int32_t level = swoop_level(b);
            swoop_set_level(b, level + (level > a->seen->y ? -0x20000 : 0x20000));
            swoop_along(b, b->vx * 2);
        } else {
            swoop_turn(obj, GO_BACK);
        }
        break;
    case GO_BACK:
        if (!swoop_along(b, b->vx))
            b->work0[SWOOP_STATE] = 4 * GO_HOME;
        swoop_rise(b);
        break;
    case GO_HOME:
        if (swoop_along(b, b->vx)) {
            swoop_turn(obj, GO_HOME);
        } else if (swoop_rise(b)) {
            if (b->work76 >> 24) {
                if (!(b->work64 >> 16))
                    swoop_state(obj, WAIT);
            } else if (!(w0_s16(obj, SWOOP_PHASE) & 0x7FFF)) {
                swoop_state(obj, PATROL);
                b->work0[SWOOP_HEIGHT] = 96;
            }
        }
        break;
    case SWOOP_EAT:
        w0_set16(obj, SWOOP_TIMER, (int16_t)(w0_s16(obj, SWOOP_TIMER) + 1));
        if (w0_s16(obj, SWOOP_TIMER) != 70)
            return 0;
        if (a)
            a->life = a->max_life;
        w0_set16(obj, SWOOP_TIMER, 0);
        swoop_turn(obj, GO_BACK);
        break;
    case WAIT:
        if (enemy_hungry(a) && a->contact & ALIFE_SEES && a->contact & ALIFE_TOUCHES_PIAN) {
            int right = a->contact & ALIFE_TOUCHES;
            b->draw_flags = (uint8_t)((b->draw_flags & ~FLIPPED) | (right ? FLIPPED : 0));
            b->vx = right ? 0x10000 : -0x10000;
            swoop_state(obj, SWOOP_HUNT);
        } else if (swoop_may_spit(sp, obj) && stage_obj_near_player(sp, b->x, b->y, b->z, UNITS(200)) >= 0) {
            int right = pl->course_pos - b->course_pos >= 0;
            if (swoop_aim(sp, obj, right, &way)) {
                b->draw_flags = (uint8_t)((b->draw_flags & ~FLIPPED) | (right ? FLIPPED : 0));
                swoop_spit(obj, way, WAIT);
            }
        }
        return 0;
    }
    return 1;
}

static void swooper_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (enemy_left_behind(sp, obj)) {
        enemy_free(sp, obj);
        return;
    }
    int waves = 1;
    if (sp->mare == b->work0[SWOOP_MARE]) {
        if (enemy_loop(sp, obj)) {
            b->anim_index = b->anim_timer = 0;
            swooper_draw(sp, obj);
            return;
        }
        if (b->draw_flags & DASHED) {
            enemy_knock(sys, sp, obj);
            return;
        }
        if (b->draw_flags & HELD)
            swoop_state(obj, SWOOP_HELD);
        touch_add(&sp->touch, obj, 40, 0x100);
        alife_follow(sp, obj);
        if (swoop_rest(b))
            b->work72 = halves(b->work72, (int16_t)(swoop_rest(b) - 1));
        waves = swooper_act(sp, obj, alife_of(sp, obj));
    }
    if (waves) {
        int32_t sn, cs;
        w0_set16(obj, SWOOP_PHASE, (int16_t)(w0_s16(obj, SWOOP_PHASE) + 0x100));
        math_sincos(w0_s16(obj, SWOOP_PHASE), &sn, &cs);
        b->y = swoop_level(b) + (int8_t)b->work0[SWOOP_HEIGHT] * sn * 4;
        path_place_obj(&sp->path, obj);
    }
    swooper_draw(sp, obj);
}

/* ---- Grabber (PRG1P 0x060B9390, PRG3P 0x060BBDDC, PRG6P 0x060B8B4C) ----
 * It walks along the course; when NiGHTS comes near it springs at them, and
 * if it touches them it carries them down to the ground, holding their input,
 * until they shake free (pressing buttons) or it lands. */

#define GRAB_STATE   4      /* obj+4: enum grab_state */
#define GRAB_SPRINGS 5      /* obj+5: springs left before it rests */
#define GRAB_MARE    6
#define GRAB_SHAKES  7      /* obj+7: buttons pressed while held */
#define GRAB_STEPS   10     /* obj+10: steps since it last turned */
#define GRAB_REST    11     /* obj+11: ticks before it springs again */
#define GRAB_TIMER   12
enum grab_state {
    GRAB_WALK, GRAB_TURN, GRAB_SPRING, GRAB_CROUCH, GRAB_CARRY, GRAB_SHAKEN, GRAB_GONE, GRAB_CUT,
    GRAB_CAUGHT = -34, GRAB_HELD = -2,
};

static void grab_state(struct obj_node *obj, enum grab_state state, int ticks)
{
    obj->b.work0[GRAB_STATE] = (uint8_t)state;
    obj->b.anim_index = obj->b.anim_timer = 0;
    w0_set16(obj, GRAB_TIMER, (int16_t)ticks);
}

static int grab_count_down(struct obj_node *obj)
{
    int left = w0_s16(obj, GRAB_TIMER) - 1;
    w0_set16(obj, GRAB_TIMER, (int16_t)left);
    return left;
}

static void grabber_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    sp->grab_busy = 0;
    grab_state(obj, GRAB_WALK, 0);
    obj->b.work0[GRAB_MARE] = (uint8_t)((uint16_t)obj->b.rot_z >> 12);
    obj->b.rot_z = 0;
    enemy_begin(sp, obj);
}

/* PRG6P 0x060B9358: the player within ahead units of it along the course and dy of its height. */
static int grab_sees_player(const struct stage_play *sp, const struct obj_node *obj, int32_t ahead, int32_t dy)
{
    int32_t d = enemy_player_dist(sp, obj), y = sp->pl_obj->b.y;
    if (d > ahead || -ahead > d)
        return 0;
    return obj->b.y > y ? y >= obj->b.y - dy : obj->b.y + dy > y;
}

/* PRG6P 0x060B93A0: keeps it 24 units under the ceiling and 16 above the ground. 1 if it had to. */
static int grab_clamp(const struct stage_play *sp, struct obj_node *obj)
{
    int32_t top, ground;
    ground_height(&sp->ground, obj->b.x, obj->b.z, obj->b.y, &top, &ground);
    if (top + UNITS(24) > obj->b.y) {
        obj->b.y = top + UNITS(24);
        return 1;
    }
    if (ground - UNITS(16) >= obj->b.y)
        return 0;
    obj->b.y = ground - UNITS(16);
    return 1;
}

/* PRG6P 0x060B9168: a step along the course, the way it faces. 1 when it should turn: it hit
 * the ground or ceiling, or has gone 128 steps. */
static int grab_walk(const struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    if (grab_clamp(sp, obj)) {
        b->work0[GRAB_STEPS] = 0;
        return 1;
    }
    b->course_pos += b->draw_flags & FLIPPED ? 0x28000 : -0x28000;
    if ((int8_t)b->work0[GRAB_MARE] != sp->mare)
        return 0;
    if ((int8_t)b->work0[GRAB_STEPS] >= 127) {
        b->work0[GRAB_STEPS] = 0;
        return 1;
    }
    b->work0[GRAB_STEPS]++;
    return 0;
}

/* PRG6P 0x060B920A: carries NiGHTS down, 48 units over it. The state after this one. */
static enum grab_state grab_carry(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    int32_t top, ground;
    ground_height(&sp->ground, pl->x, pl->z, b->y, &top, &ground);
    if (ground - UNITS(16) < b->y) {
        /* 0x060B9288: on the ground, it throws NiGHTS back, hurt. */
        pl->vx = (int32_t)((uint32_t)-pl->vx << 1);
        pl->vy = (int32_t)((uint32_t)-pl->vy << 1);
        player_hurt_begin(sp);
        for (int i = 0; i < 3; i++) {
            /* A spark (func_06043F5A, not ported) from a random number and four more. */
            for (int n = 0; n < 5; n++)
                stage_random(sp);
            sfx_play(4, 1, 55);             /* PRG6P 0x060B92D2 */
        }
        sp->grab_busy = 0;
        return GRAB_GONE;
    }
    b->y += 0x28000;
    pl->y = b->y - UNITS(48);
    b->course_pos = pl->course_pos;
    b->course = pl->course;
    w0_set16(sp->pl_obj, 4, 0);
    pl->rot_z = 0;
    b->rot_z = b->draw_flags & FLIPPED ? -0x4000 : 0x4000;
    sp->pl.flags |= PLAYER_INPUT_LOCK;
    sp->pl.held = 0;
    if (!(sp->gs.pad1.trig & 0x70u) || (int8_t)++b->work0[GRAB_SHAKES] <= 3)
        return GRAB_CARRY;
    /* 0x060B92E8: shaken off. */
    sfx_play(3, 3, 3);                      /* PRG6P 0x060B92F8 */
    sp->pl.flags &= (uint8_t)~PLAYER_INPUT_LOCK;
    b->work0[GRAB_REST] = 60;
    b->x -= pl->vx;
    b->y -= pl->vy;
    b->rot_z = 0;
    sp->grab_busy = 0;
    return GRAB_SHAKEN;
}

/* 0x060B8F5C. 0 if NiGHTS' dash has sent it flying. */
static int grab_spring(struct obj_sys *sys, struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    if ((uint32_t)pl->work64 >> 24 || sp->pl.mode == PLAYER_MODE_HOLD || sp->pl.mode == 20 ||
        sp->grab_busy || pl->work0[6]) {
        grab_state(obj, GRAB_WALK, 100);
        b->rot_z = 0;
    } else if (grab_sees_player(sp, obj, UNITS(21), UNITS(24))) {
        if (sp->pl.dash_timer) {
            b->work0[GRAB_STATE] = (uint8_t)GRAB_HELD;
            enemy_knock(sys, sp, obj);
            return 0;
        }
        sfx_play(3, 3, 2);                  /* PRG6P 0x060B903C */
        grab_state(obj, GRAB_CARRY, 0);
        b->work0[GRAB_SHAKES] = 0;
        return 1;
    } else if (stage_trail_cut(sp, obj, 36) == -1) {
        grab_state(obj, GRAB_CUT, 0);
    } else if (grab_count_down(obj) <= 0) {
        if (--b->work0[GRAB_SPRINGS]) {
            grab_state(obj, GRAB_CROUCH, 10);
        } else {
            grab_state(obj, GRAB_WALK, 100);
            b->rot_z = 0;
        }
    }
    b->course_pos += b->vx;
    b->y += b->vy;
    if (grab_clamp(sp, obj))
        b->vy = -b->vy;
    return 1;
}

/* A tick of its state. 0 if the object has gone its own way since, 1 if NiGHTS may take hold
 * of it, 2 if not. */
static int grabber_act(struct obj_sys *sys, struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    switch ((enum grab_state)(int8_t)b->work0[GRAB_STATE]) {
    case GRAB_WALK:     /* 0x060B8E6C */
        if (grab_walk(sp, obj))
            grab_state(obj, GRAB_TURN, 0);
        if (w0_s16(obj, GRAB_TIMER)) {
            grab_count_down(obj);
        } else if (stage_trail_cut(sp, obj, 36) == -1) {
            grab_state(obj, GRAB_CUT, 0);
        } else if (grab_sees_player(sp, obj, UNITS(105), UNITS(96)) && !b->work0[GRAB_REST]) {
            grab_state(obj, GRAB_CROUCH, 8);
            b->work0[GRAB_SPRINGS] = 3;
        }
        return 1;
    case GRAB_TURN:     /* 0x060B8ED8 */
        if (b->anim_index == 5) {
            b->draw_flags ^= FLIPPED;
            grab_state(obj, GRAB_WALK, 0);
        }
        return 1;
    case GRAB_CROUCH: { /* 0x060B8EEE */
        if (grab_count_down(obj) > 0)
            return 1;
        int32_t dx = enemy_player_dist(sp, obj), dy = pl->y - b->y;
        b->rot_z = math_atan2(dx, dy);
        stage_normalize2d(&dx, &dy);
        b->vx = (int32_t)((uint32_t)dx << 3);
        b->vy = (int32_t)((uint32_t)dy << 3);
        grab_state(obj, GRAB_SPRING, 36);
        b->work0[GRAB_SHAKES] = 0;
        return 2;
    }
    case GRAB_SPRING:
        return grab_spring(sys, sp, obj) ? 2 : 0;
    case GRAB_CARRY: {  /* 0x060B9094 */
        pl->work64 = (int32_t)(((uint32_t)pl->work64 & 0x00FFFFFFu) | (60u << 24));
        sp->grab_busy = 1;
        enum grab_state next = pl->work0[6] ? GRAB_SHAKEN : grab_carry(sp, obj);
        if (next != GRAB_CARRY)
            grab_state(obj, next, 0);
        return 2;
    }
    case GRAB_SHAKEN:   /* 0x060B90EA */
        if ((int8_t)b->work0[GRAB_REST] > 0 && --b->work0[GRAB_REST])
            return 2;
        b->work0[GRAB_REST] = 0;
        grab_state(obj, GRAB_WALK, 100);
        return 2;
    case GRAB_GONE:     /* 0x060B910E: after throwing NiGHTS. Its record stays. */
        sp->pl.flags &= (uint8_t)~PLAYER_INPUT_LOCK;
        stage_mark_collected(sp, obj);
        obj_free(sys, obj);
        return 0;
    case GRAB_CUT:      /* 0x060B9138: it has cut the trail */
        if (b->anim_index > 5) {
            const uint8_t *d = stage_mem(sp, enemy_script(sp, enemy_type_of(sp, obj), GRAB_CUT) + 32, 8);
            if (d) {
                b->x -= (int32_t)be32(d);
                b->y -= (int32_t)be32(d + 4);
            }
            b->rot_z = 0;
            grab_state(obj, GRAB_WALK, 0);
        }
        return 1;
    default:
        return 1;
    }
}

/* PRG6P 0x060B8BBC */
static void grabber_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (enemy_not_now(sp, obj, (int8_t)b->work0[GRAB_MARE]))
        return;
    if (enemy_left_behind(sp, obj)) {
        enemy_free(sp, obj);
        return;
    }
    if (!sp->gs.freeze) {
        if ((int8_t)b->work0[GRAB_STATE] == GRAB_CAUGHT) {
            if (enemy_spiral(sp, obj))
                caught_draw(sp, obj);
            return;
        }
        if (enemy_loop(sp, obj)) {
            sp->pl.flags &= (uint8_t)~PLAYER_INPUT_LOCK;
            b->work0[GRAB_STATE] = (uint8_t)GRAB_CAUGHT;
            b->anim_index = b->anim_timer = 0;
            caught_draw(sp, obj);
            return;
        }
        if (b->draw_flags & DASHED) {
            b->work0[GRAB_STATE] = (uint8_t)GRAB_HELD;
            enemy_knock(sys, sp, obj);
            return;
        }
        int touchable = 1;
        if (b->draw_flags & HELD) {
            b->work0[GRAB_STATE] = (uint8_t)GRAB_HELD;
        } else {
            if ((int8_t)b->work0[GRAB_STATE] < 0)
                grab_state(obj, GRAB_WALK, 0);
            spr_anim_step(sp, obj, enemy_script(sp, enemy_type_of(sp, obj), b->work0[GRAB_STATE]));
            int went = grabber_act(sys, sp, obj);
            if (!went)
                return;
            touchable = went == 1;
        }
        if (touchable && sp->mare == (int8_t)b->work0[GRAB_MARE])
            touch_add(&sp->touch, obj, 40, 0x100);
    }
    if (!sp->gs.draw_pass)
        return;
    path_place_obj(&sp->path, obj);
    alife_follow(sp, obj);
    enemy_draw_unscaled(sp, b);
}
