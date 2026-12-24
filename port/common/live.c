/* Single-player flight. Object positions, models, sprite parts and texture
 * IDs refer to the normal-stage overlays and PCOMH. */
#include "stage_internal.h"

#include "be.h"
#include "sfx.h"
#include "sprite.h"
#include "../platform/platform.h"

#define UNIT 65536
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* Platform buttons have the disc's raw layout. player_update consumes the
 * remapped digital pad (UDLR in the low nibble, actions in bits 4..6). */
static uint16_t buttons(uint32_t p)
{
    return (uint16_t)(((p >> 12) & 15) | ((p & (PAD_A | PAD_B | PAD_C)) >> 4) |
                      ((p & PAD_R) ? 0x800 : 0) | ((p & PAD_L) ? 0x1000 : 0));
}

void live_input(struct stage_play *sp, uint32_t held, uint32_t pressed)
{
    sp->live.held = buttons(held);
    sp->live.pending |= buttons(pressed);
}

/* What an enemy, a hit, a paraloop and the like show, and the points they give. */
void live_event(struct stage_play *sp, enum live_event kind, const struct obj_body *b)
{
    struct live_state *l = &sp->live;
    if (l->status != LIVE_PLAYING) return;
    if (kind == LIVE_ENEMY) {
        ++l->enemies;
        score_add(sp, 200, 1);
    } else if (kind == LIVE_HIT) {
        sp->score.links = sp->score.link_time = 0;
    }
    struct live_burst *f = &l->bursts[l->next_burst];
    *f = (struct live_burst){ .x = b->x, .y = b->y, .z = b->z, .age = 1, .kind = kind };
    if (kind == LIVE_LOOP) f->radius = b->vz + b->vz/2;
    if (kind == LIVE_BREAK) f->y -= 192 * UNIT;
    l->next_burst = (l->next_burst + 1) % COUNT(l->bursts);
}

static int near(const struct obj_body *a, const struct obj_body *b, int radius)
{
    int x = (a->x - b->x) >> 16, y = (a->y - b->y) >> 16, z = (a->z - b->z) >> 16;
    return x*x + y*y + z*z < radius * radius;
}

/* PRG4P D93E and DC14. Each pair alternates on opposite phases.
 * The last two materials use four contiguous 24x32 frames each. */
static void garden_materials(struct tex_state *t, unsigned tick)
{
    if (t->n_model < 440) return;
    for (unsigned i = 0; i < 14; ++i) {
        struct tex_entry *e = &t->model[422+i];
        unsigned frame = ((tick >> 3) ^ i) & 1;
        e->srca = e->pad + frame*(i < 2 ? 0x10 : 0x20);
    }
    for (unsigned i = 438; i < 440; ++i)
        t->model[i].srca = t->model[i].pad + ((tick >> 2) & 3)*0x30;
}

/* A frame of a cycle of textures: tables of (which one, ctrl to OR). */
static void cycle_texture(struct stage_play *sp, unsigned slot, uint32_t table, unsigned step, unsigned first)
{
    const uint8_t *e = gmem_at(&sp->mem, table + 4*step, 4);
    if (e) sp->live.slots[slot] = (struct dyn_tex_slot){ first + be16(e), be16(e+2) };
}

/* 0x0603D336, on the manager list: the materials that change by themselves, before
 * the objects using them. (The chips' palette is in tex.c.) */
void materials_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    uint8_t *ticks = &obj->b.work0[0], *spin = &obj->b.work0[1];
    tex_animate_shading(&sp->tex, sp->gs.tick_count);
    if (sp->gs.stage == 6) garden_materials(&sp->tex, sp->gs.tick_count);
    if (!(sp->gs.tick_count & 3)) {
        *spin = (*spin + 1) % 14;
        cycle_texture(sp, 1, 0x0603D670, *spin, 219);
        cycle_texture(sp, 2, 0x0603D670, *spin, 223);
    }
    *ticks = (*ticks + 1) % 64;
    cycle_texture(sp, 0, 0x0603D5F0, *ticks / 2, 281);
    /* Four phases of Spring Valley's small animated scenery. */
    if (sp->gs.stage == 0)
        for (unsigned i = 0; i < 4; ++i)
            cycle_texture(sp, 16+i, 0x0603D6A8, (*ticks/4 + i) & 3, 385);
}

/* PRG*P sprite tables, keyed by the initial handler in the placement list.
 * A zero frame count selects the state scripts instead of a fixed cycle. */
static const struct enemy_type enemies[6][3] = {
    {{0x9C60,0x70AC,3,HOVER}, {0x8A8E,0x4A68,4,SWOOP}, {0x9390,0x62D4,0,GRAB}},
    {{0xD020,0x8510,9,HOP},   {0xBE40,0x44E0,4,SWOOP}, {0xC7AE,0x610C,0,CHASE}},
    {{0xC664,0xA04C,3,SWOOP}, {0xB71C,0x5F7C,0,STRIKE}, {0xBDDC,0x8F38,0,GRAB}},
    {{0xC5A4,0x6E04,0,STRIKE}, {0xBC5E,0x5418,3,SWOOP}, {0xCCA8,0xA0C0,3,SWOOP}},
    {{0xB540,0x4718,0,STRIKE}, {0xBC56,0x7A94,0,CHASE}, {0xC542,0x9CC4,3,SWOOP}},
    {{0x8B4C,0x4738,0,GRAB},  {0x942E,0x5AF8,0,CHASE}, {0x9CC4,0x7CA4,3,SWOOP}},
};

const struct enemy_type *enemy_type_for(unsigned stage, uint32_t handler)
{
    if (stage / 2 >= COUNT(enemies)) return NULL;
    const struct enemy_type *group = enemies[stage/2];
    for (unsigned i = 0; i < COUNT(enemies[0]); ++i) {
        const struct enemy_type *e = &group[i];
        unsigned init = PRG_OVERLAY_BASE + e->init;
        if (handler == init || (e->motion == GRAB && handler == init + 0x70) ||
            (e->motion == HOP && handler == init + 0x80)) return e;
    }
    return NULL;
}

/* The code and its table move together between overlays. The eight
 * state script pointers are at fixed offsets from the init function. */
uint32_t enemy_script(const struct stage_play *sp, const struct enemy_type *e, unsigned state)
{
    if (!e || state >= 8) return 0;
    unsigned offset = e->init + 4*state;
    switch (e->motion) {
    case GRAB:   offset += 0x230; break;
    case STRIKE: offset -= 0x20; break;
    case CHASE:  offset -= 0x2e; break;
    default: return 0;
    }
    return offset + 4 <= sp->prg_size ? be32(sp->prg + offset) : 0;
}

static void upload_enemy(const struct stage_play *sp, const struct enemy_type *e,
                         void (*upload)(const struct tex_entry *))
{
    unsigned gfx = PRG_OVERLAY_BASE + e->gfx;
    if (!e->frames) {
        /* Only load frames reached by the implemented states. A script
         * ends with a negative frame number, as in spr_anim_step. */
        unsigned states = e->motion == GRAB ? 0xff : e->motion == STRIKE ? 0xe3 : 0x4f;
        for (unsigned i = 0; i < 8; ++i) {
            if (!(states & (1u << i))) continue;
            unsigned at = enemy_script(sp, e, i) - PRG_OVERLAY_BASE;
            for (unsigned j = 0; j < 256 && at < sp->prg_size && sp->prg_size-at >= 2; ++j, at += 4) {
                int frame = (int16_t)be16(sp->prg + at);
                if (frame < 0) break;
                stage_sprite_frame(sp, gfx, frame, upload);
            }
        }
    }
    for (unsigned f = 0; f < e->frames; ++f)
        stage_sprite_frame(sp, gfx, f, upload);
    if (e->motion == HOP)
        for (unsigned f = 0; f < 24; ++f) stage_sprite_frame(sp, 0x060BA704, f, upload);
}

struct upload_model {
    const struct tex_state *tex;
    void (*upload)(const struct tex_entry *);
};

static void upload_model_texture(void *user, unsigned id)
{
    const struct upload_model *u = user;
    if (id <= u->tex->n_model)
        u->upload(&u->tex->model[id - 1]);
}

void live_textures(const struct stage_play *sp, void (*upload)(const struct tex_entry *))
{
    const unsigned ranges[][2] = {{30,32},{38,46},{54,58},{94,96}};
    object_textures(sp, upload);
    for (unsigned i = 0; i < COUNT(ranges); ++i)
        for (unsigned id = ranges[i][0]; id <= ranges[i][1] && id <= sp->tex.n_sprite; ++id)
            upload(&sp->tex.sprite[id-1]);
    switch (sp->gs.stage) {
    case 0:
        for (unsigned i = 0; i < 4; ++i)
            stage_sprite_frame(sp, 0x060B88C0, i, upload);
        stage_sprite_frame(sp, 0x060B883E, 0, upload);
        for (unsigned i = 0; i < 32; ++i)       /* leaves */
            if (!stage_sprite_frame(sp, 0x060B84BC, i, upload)) break;
        break;
    case 2:
        stage_sprite_frame(sp, 0x060BBD70, 0, upload);
        stage_sprite_frame(sp, 0x060BBD88, 0, upload);
        break;
    case 4: {
        const uint8_t *frames = gmem_at(&sp->mem, 0x060BD68C, 12);
        if (frames)
            for (unsigned i = 0; i < 3; ++i)
                stage_sprite_frame(sp, be32(frames+i*4), 0, upload);
        break;
    }
    case 6:
        /* Some frames share addresses but differ in size. The uploader
         * de-duplicates exact matches of address and dimensions. */
        for (unsigned id = 423; id <= 440 && id <= sp->tex.n_model; ++id) {
            if (id == 437 || id == 438) continue;
            struct tex_entry frame = sp->tex.model[id-1];
            unsigned step = id < 425 ? 0x10 : id < 439 ? 0x20 : 0x30;
            for (unsigned i = 1; i < (id < 439 ? 2 : 4); ++i) {
                frame.srca = frame.pad + i*step;
                upload(&frame);
            }
        }
        for (unsigned i = 0; i < 3; i++) {
            const uint8_t *pair = gmem_at(&sp->mem, 0x060B0888 + i*8, 8);
            if (!pair) continue;
            for (unsigned f = 0; f < 9; f++)
                if (!stage_sprite_frame(sp, be32(pair), f, upload)) break;
        }
        break;
    }
    /* NiGHTS' normal and morph forms. */
    for (unsigned id = 1; id <= 75; ++id)
        upload(&sp->tex.model[id-1]);
    /* The child, seen with NiGHTS at the end of a mare. */
    struct upload_model to = { &sp->tex, upload };
    uint8_t child = player_stage_child(sp->gs.stage);
    player_form_textures(&sp->mem, child, upload_model_texture, &to);
    /* The alarm clock, its hands and its light, and the spark of a hit (night.c). */
    static const uint32_t night[] = { 0x0608B194, 0x0608B1F0, 0x0608B24C, 0x06090640 };
    for (unsigned i = 0; i < COUNT(night); i++)
        model_textures(&sp->mem, night[i], upload_model_texture, &to);
    for (unsigned i = 0; i < 32; i++)
        if (!stage_sprite_frame(sp, 0x060149FC, i, upload)) break;
    /* The bodies' animation frames, less the other child's (45..50 Elliot, 51..56 Claris). */
    for (unsigned i = 0; i < sp->tex.boot_frames && i < TEX_FRAMES_MAX; i++)
        if (i < 45 || i > 56 || (i < 51) == (child == 1))
            upload(&(struct tex_entry){ .srca = sp->tex.frames[i], .size = sp->tex.frame_size[i] });
    for (unsigned i = 0; i < COUNT(enemies[0]); ++i)
        upload_enemy(sp, &enemies[sp->gs.stage/2][i], upload);
}

static void draw_stage_sprite(struct stage_play *sp, const struct obj_body *b, int patrol)
{
    if (!sp->draw || !sp->draw->zl || b->rot_x <= 0) return;
    const uint8_t *table = stage_sprite_frame(sp, b->gfx, b->frame, NULL);
    if (!table) return;
    struct sprite_obj spr = { .frames = table, .frame = b->frame, .scale_x = b->rot_x,
                              .angle = b->rot_z, .flags = (uint16_t)b->draw_flags << 8 };
    struct sprite_ctx ctx = { .mctx = sp->draw->ctx, .tex_table = sp->tex.sprite,
                              .tex_count = sp->tex.n_sprite };
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    if (patrol) {
        spr.angle = 0;
        spr.flags = mtx_top(&sp->ms)->m[0][3] < 0 ? 0x4000 : 0;
    }
    sprite_draw_billboard(&ctx, &sp->ms, sp->draw->zl, &spr);
    mtx_pop(&sp->ms);
}

/* 0603C4E2 and 0603C594. A caught enemy reuses its velocity fields
 * for the loop centre, with yaw, azimuth and elevation in the low words.
 * Its radius and sprite scale each decrease by 1/64 of the initial value. */
void enemy_spiral_start(struct obj_body *b, const struct obj_body *loop)
{
    int32_t sn, cs;
    math_sincos(loop->rot_y, &sn, &cs);
    int32_t dx = (b->x - loop->x)*4, dz = (b->z - loop->z)*4;
    int x = math_mul_hi(cs, dx) - math_mul_hi(sn, dz);
    int y = (b->y - loop->y) >> 16;
    int z = math_mul_hi(cs, dz) + math_mul_hi(sn, dx);
    unsigned r2 = x*x + y*y;
    b->vx = loop->x;
    b->vy = loop->y;
    b->vz = loop->z;
    b->rot_y = loop->rot_y;
    b->work64 = math_atan2(x, y);
    b->work68 = math_atan2(math_sqrt(r2), z);
    b->work0[0] = (int16_t)loop->color < 0;
    b->course_pos = math_sqrt(r2 + z*z) * (4*UNIT);
    b->work76 = b->course_pos >> 6;
    b->work72 = b->rot_x * (UNIT/64);
    b->work16 = 0;
}

int enemy_spiral_step(struct obj_body *b)
{
    int32_t radius = b->course_pos - b->work76;
    if (radius < 0 || !b->rot_x) return 0;
    b->course_pos = radius;
    int32_t sn, cs;
    math_sincos(b->work68, &sn, &cs);
    int32_t z = math_mul_hi(sn, radius) * UNIT;
    int32_t r = math_mul_hi(cs, radius) * 4;
    int spin = b->work0[0] ? 0x800 : -0x800;
    b->rot_z += spin;
    b->work64 = (int16_t)(b->work64 + spin);
    math_sincos(b->work64, &sn, &cs);
    int32_t x = cs * r;
    b->y = b->vy + sn * r;
    math_sincos(-b->rot_y, &sn, &cs);
    b->x = b->vx + math_fxmul(cs*4, x) - math_fxmul(sn*4, z);
    b->z = b->vz + math_fxmul(cs*4, z) + math_fxmul(sn*4, x);
    int scale = b->rot_x * UNIT + (uint16_t)b->work16 - b->work72;
    if (scale < 0) scale = 0;
    b->rot_x = scale >> 16;
    b->work16 = (int16_t)scale;
    return 1;
}

static void spin_out(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (!enemy_spiral_step(&obj->b)) obj_free(sys, obj);
    else if (sp->gs.draw_pass) draw_stage_sprite(sp, &obj->b, 0);
}

/* First second of 0603C79C. Travel at 3/4 of the dash impulse and
 * ricochet at the ground and ceiling. The stun sequence is still pending. */
static void tumble(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (!b->anim_timer--) {
        obj_free(sys, obj);
        return;
    }
    b->course_pos += b->vx;
    b->y += b->vy;
    path_place_obj(&sp->path, obj);
    int32_t top, floor;
    ground_height(&sp->ground, b->x, b->z, b->y, &top, &floor);
    if (b->y > floor || b->y < top) {
        b->y = b->y > floor ? floor : top;
        b->vy = -(b->vy >> 1);
        b->vx -= b->vx >> 2;
    }
    b->rot_z += b->vx < 0 ? -0x800 : 0x800;
    if (sp->gs.draw_pass) draw_stage_sprite(sp, b, 0);
}

static void defeat(struct stage_play *sp, struct obj_node *o, int caught)
{
    struct obj_body *b = &o->b;
    live_event(sp, LIVE_ENEMY, b);
    sfx_play(3, 1, caught ? 47 : 48);
    /* Detach contact before the next tick. The sprite continues on the
     * effect list and can no longer hurt the player or score twice. */
    struct touch_list *tl = &sp->touch;
    int n = 0;
    for (int i = 0; i < tl->count; ++i)
        if (tl->pt[i].obj != o) tl->pt[n++] = tl->pt[i];
    tl->count = n;
    if (o->spawn_slot) sp->spawn.slots[o->spawn_slot-1].state = SPAWN_REMOVED;
    o->spawn_slot = 0;
    obj_move_to_list(&sp->gs.objs, o, OBJ_LIST_EFFECT);
    b->draw_flags = 0;
    b->rot_z = 0;
    if (caught) {
        enemy_spiral_start(b, &sp->paraloop->b);
        o->handler = spin_out;
        o->handler_id = 0x0603C594;
    } else {
        const struct obj_body *pl = &sp->pl_obj->b;
        b->vx = pl->vx + (pl->vx >> 1);
        b->vy = pl->vy + (pl->vy >> 1);
        b->anim_timer = 60;
        o->handler = tumble;
        o->handler_id = 0x0603C79C;
    }
}

static void enemy(struct stage_play *sp, struct obj_node *o, const struct enemy_type *e, int draw)
{
    struct obj_body *b = &o->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    unsigned tick = sp->gs.tick_count + 11*o->spawn_slot;
    if (!near(b, pl, 1024)) return;
    if (e->motion == HOP && b->work0[5] != sp->mare) return;
    if (e->motion == GRAB && b->work0[6] != sp->mare) return;
    if ((e->motion == STRIKE || e->motion == CHASE) &&
        (b->work0[10] != sp->mare || b->frame < 0)) return;
    if (e->motion == STRIKE && !near(b, pl, 384)) return;
    int patrol = e->motion == SWOOP || e->motion == HOVER;
    if (patrol) {
        if (!b->anim_index) {
            b->work68 = b->x;
            b->work72 = b->y;
            b->work76 = b->z;
            b->anim_index = 1;
        }
        int32_t sn, cs;
        math_sincos_fx((int16_t)(tick * 320), &sn, &cs);
        b->x = b->work68 + cs * (e->motion == SWOOP ? 38 : 10);
        b->y = b->work72 + sn * (e->motion == SWOOP ? 48 : 18);
        b->z = b->work76 + sn * 12;
    }
    b->gfx = PRG_OVERLAY_BASE + e->gfx;
    if (patrol) b->frame = (tick / 6) % e->frames;
    b->rot_x = 256;
    int contact = near(b, pl, 40);
    int holding = (sp->pl.mode == PLAYER_MODE_HOLD && sp->pl.held_obj == o) ||
                  (e->motion == GRAB && b->work0[4] == 4);
    int knocked = !patrol && (b->draw_flags & 4);
    int caught = stage_paraloop_hit(sp, o, 20) >= 0;
    if (!holding && (knocked || caught || (contact && sp->pl.dash_timer))) {
        defeat(sp, o, caught);
        return;
    }
    if (contact && (patrol || e->motion == HOP)) stage_enemy_hit(sp);
    if (draw) draw_stage_sprite(sp, b, patrol);
}

static void objective(struct stage_play *sp, const struct obj_body *b, int palace, int remaining);

static void objects(struct stage_play *sp, int draw)
{
    struct obj_sys *sys = &sp->gs.objs;
    int idx = sys->lists[OBJ_LIST_STAGE].head_idx;
    while (idx >= 0) {
        struct obj_node *o = &sys->pool[idx];
        idx = o->next_idx; /* a collected object can free itself */
        switch (o->handler_id) {
        case 0x0603D9B6:
            if (draw) objective(sp, &o->b, 1, 0);
            break;
        default:
            if (!o->spawn_slot) break;
            const struct enemy_type *e = enemy_type_for(sp->gs.stage, o->handler_id);
            if (e) enemy(sp, o, e, draw);
            else if (draw) live_scenery(sp, o);
            break;
        }
    }
    for (int i = sys->lists[OBJ_LIST_EFFECT].head_idx; i >= 0; i = sys->pool[i].next_idx) {
        struct obj_node *o = &sys->pool[i];
        if (o->handler_id == 0x0603F238 || o->handler_id == 0x0603F5CC) {
            if (!draw) continue;
            struct obj_body cap = o->b;
            cap.y -= 192 * UNIT;
            objective(sp, &cap, 0, o->handler_id == 0x0603F5CC ? be16(cap.work0+8) : 0);
        }
    }
}

/* Overlay and particle coordinates are in the Saturn's 352 x 224 window. */
static void sprite(const struct stage_play *sp, unsigned id, int x, int y, int w, int h, int32_t z)
{
    if (!id || id > sp->tex.n_sprite || w <= 0 || h <= 0 ||
        x+w <= 0 || y+h <= 0 || x >= 352 || y >= 224) return;
    const struct tex_entry *e = &sp->tex.sprite[id-1];
    struct vdp1_cmd c = { .ctrl = 0x1001, .pmod = 0x1088, .srca = e->srca, .size = e->size,
                          .colr = e->colr, .xa = x, .ya = y, .xc = x+w-1, .yc = y+h-1 };
    vdp1_zsort_insert(sp->draw->zl, &c, z);
}

static void number(const struct stage_play *sp, unsigned value, int right, int y, int digits, int large)
{
    do {
        int width = large ? 15 : 10;
        right -= width;
        sprite(sp, (large ? 1 : 14) + value % 10, right, y, width, large ? 20 : 16, 0);
        value /= 10;
    } while (--digits > 0 || value);
}

static void rect(const struct stage_play *sp, int x, int y, int w, int h, unsigned col)
{
    struct vdp1_cmd c = { .ctrl = 0x1004, .colr = col | 0x8000,
                          .xa=x, .ya=y, .xb=x+w, .yb=y, .xc=x+w, .yc=y+h, .xd=x, .yd=y+h };
    vdp1_zsort_insert(sp->draw->zl, &c, 0);
}

static void live_counts(const struct stage_play *sp)
{
    const struct live_state *l = &sp->live;
    rect(sp, 7, 5, 77, 17, 0x3005);
    rect(sp, 302, 5, 28, 17, 0x3005);
    rect(sp, 293, 24, 37, 17, 0x3005);
    number(sp, l->status == LIVE_CLEAR ? score_total(sp) : sp->score.points, 81, 6, 7, 0);
    sprite(sp, CHIP_TEX_ID, 286, 6, 17, 17, 0);
    number(sp, sp->chips_held, 327, 6, 2, 0);
    sprite(sp, ITEM_TEX_FIRST, 274, 25, 16, 16, 0);
    number(sp, sp->stars_held, 327, 25, 3, 0);
    for (int i = 0; i < 5; ++i) {
        int collected = i == 4 || i < sp->mare || (i == sp->mare && sp->dualized > 0);
        sprite(sp, 54+i, 8 + 16*i, collected ? 25 : 29, collected ? 16 : 10, collected ? 14 : 9, 0);
    }
    sprite(sp, 31, 124, 206, 104, 9, 0);
    if (sp->dash_stock) sprite(sp, 32, 126, 209, sp->dash_stock, 3, 0);
}

static void live_hud(const struct stage_play *sp)
{
    const struct live_state *l = &sp->live;
    unsigned seconds = (sp->gs.time_left + 59) / 60;
    /* Dark backplates keep small white digits legible over snow and clouds. With the counts
     * on a second screen, only what needs an answer at once stays: the last seconds, the
     * links and the acrobat time. */
    if (!l->panel || seconds <= 10) {
        rect(sp, 152, 4, 48, 22, 0x3005);
        if (seconds <= 10 && (sp->gs.tick_count & 16))
            rect(sp, 150, 3, 52, 24, 0x181B);
        number(sp, seconds, 199, 5, 3, 1);
    }
    if (!l->panel) live_counts(sp);
    if (sp->score.links > 1) {
        number(sp, sp->score.links - 1, 63, 49, 1, 1);
        sprite(sp, 30, 65, 48, 56, 23, 0);
    }
    if (l->acrobat_ticks) {
        rect(sp, 124, 199, (l->acrobat_ticks + 4) / 5, 3, 0x5AFF);
        number(sp, l->tricks, 188, 180, 2, 0);
    }
}

static int project(struct stage_play *sp, int32_t x, int32_t y, int32_t z, int *px, int *py)
{
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, x, y, z);
    const struct mtx34 *m = mtx_top_const(&sp->ms);
    int32_t depth = m->m[2][3];
    if (depth >= 32*UNIT && depth < sp->far_clip) {
        int32_t inv = math_div64(256, 0, depth);
        *px = 176 + math_mul_hi(inv, m->m[0][3]);
        *py = 112 + math_mul_hi(inv - (inv>>3), m->m[1][3]);
    } else depth = 0;
    mtx_pop(&sp->ms);
    return depth;
}

static void objective(struct stage_play *sp, const struct obj_body *b, int palace, int remaining)
{
    int x, y;
    int z = project(sp, b->x, b->y - (palace ? 132*UNIT : 0), b->z, &x, &y);
    if (!z || z > 900*UNIT) return;
    int32_t sn, cs;
    math_sincos((int16_t)(sp->gs.tick_count*720), &sn, &cs);
    if (palace) {
        y += sn >> 12;
        sprite(sp, 54 + sp->mare, x-12, y-12, 24, 24, z);
        sprite(sp, 42 + sp->gs.tick_count/4%5, x-9+(cs>>10), y-9, 18, 18, z-1);
    } else if (remaining > 108) {
        int radius = (remaining - 108) * 3;
        for (unsigned i = 0; i < sp->chips_held && i < 8; ++i) {
            math_sincos((int16_t)(sp->gs.tick_count*880 + i*8192), &sn, &cs);
            sprite(sp, CHIP_TEX_ID, x-7+((sn*radius)>>14), y-7+((cs*radius)>>14), 14, 14, z-1);
        }
    }
}

static void effects(struct stage_play *sp)
{
    unsigned tick = sp->gs.tick_count;
    int dash = sp->pl.dash_timer != 0 || sp->live.acrobat_ticks;
    const struct obj_body *p = &sp->pl_obj->b;
    for (int i = 2; i < (dash ? 44 : 32); i += 2) {
        const struct trail_point *t = &sp->trail[((sp->trail_head >> 4) - i) & 255];
        if (t->x == p->x && t->y == p->y && t->z == p->z) continue;
        int x, y;
        int z = project(sp, t->x, t->y, t->z, &x, &y);
        if (!z) continue;
        int size = (dash ? 17 : 11) - i/3;
        int offset = (int)((tick + i*3) & 7) - 4;
        sprite(sp, 42 + ((tick/2+i) % 5), x-size/2, y+offset-size/2, size, size, z);
        if (sp->live.acrobat_ticks)
            sprite(sp, 38 + ((tick/2+i) % 4), x-size/2, y-offset-size/2+9, size, size, z);
    }
    for (unsigned i = 0; i < COUNT(sp->live.bursts); ++i) {
        const struct live_burst *f = &sp->live.bursts[i];
        if (!f->age) continue;
        int x, y;
        int z = project(sp, f->x, f->y, f->z, &x, &y);
        if (!z) continue;
        int age = f->age;
        int top = y-24-age;
        if (top >= 43 && top < 182 && !(x < 144 && top < 74) && x >= 22 && x < 340) {
            if (f->kind == LIVE_HIT) {
                rect(sp, x-9, top+7, 7, 3, 0x001F);
                number(sp, 5, x+10, top, 1, 0);
            }
        }
        int loop = f->kind == LIVE_LOOP;
        int blast = f->kind == LIVE_ENEMY || f->kind == LIVE_BREAK;
        if (blast && age <= 18)
            sprite(sp, 94+(age-1)/6, x-24, y-24, 48, 48, z);
        if (age > 30) continue;
        int count = loop ? 24 : blast ? 12 : 6;
        /* 06018A14 scales the shrinking ring by its measured loop radius. */
        int radius = loop ? ((f->radius - 3*(age-1)) * 256) / (z >> 16)
                          : age * (blast ? 2 : 1);
        if (radius <= 0) continue;
        for (int k = 0; k < count; k++) {
            int32_t sn, cs;
            math_sincos((int16_t)(k * (65536/count) + age*(loop ? 256 : 320)), &sn, &cs);
            int w = (loop ? 16 : 12) - age/3;
            int u = x + ((cs * radius) >> 14) - w/2;
            int v = y + ((sn * radius) >> 14) - w/2;
            unsigned id = f->kind == LIVE_HIT ? 38 + age%4 : 42 + (k+age/3)%5;
            sprite(sp, id, u, v, w, w, z-1);
        }
    }
}

void live_tick(struct stage_play *sp)
{
    struct live_state *l = &sp->live;
    if (l->status != LIVE_PLAYING) return;
    struct pad_state *pad = &sp->gs.pad1;
    pad->held = l->held | l->pending;
    pad->trig = l->pending;
    pad->pad_type = 4;
    l->pending = 0;
    if (l->invulnerable) l->invulnerable--;
    if (sp->paraloop_bigger > 0) sp->paraloop_bigger--;
    if (l->acrobat_ticks) {
        if ((pad->trig & 0x1800) && sp->pl.mode == PLAYER_MODE_FLIGHT) l->tricks++;
        if (!--l->acrobat_ticks && l->tricks) score_bonus(sp, 10 * l->tricks, 1);
    }
    for (unsigned i = 0; i < COUNT(l->bursts); ++i)
        if (l->bursts[i].age && ++l->bursts[i].age > 40) l->bursts[i].age = 0;
    int draw = sp->gs.draw_pass && sp->draw && sp->draw->zl;
    stage_tick(sp);
    if (draw) live_hud(sp);
    objects(sp, draw);
    if (draw) effects(sp);
}
