/* The standard objects the dreams share: 0NIGHTS' handlers that are neither
 * pickups (stage.c), rings (rings.c) nor the Ideya Capture (capture.c). */
#include "stage_internal.h"

#include "be.h"
#include "live.h"

/* ---- Flurries (0x06040E74): a slope that sheds flakes ---- */

#define FLAKE_MODEL     0x060A2558u

/* The flake's fields: work0+4 its size, 16.16; +8 its time left, which the game also
 * turns it by; +10 its roll. */
#define FLAKE_SIZE  4
#define FLAKE_TIME  8
#define FLAKE_ROLL  10

/* 0x06040F70 */
static void flake_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    int time = w0_s16(obj, FLAKE_TIME) - 1;
    if (time < 0) {
        obj_free(sys, obj);
        return;
    }
    b->vx -= 0x1000;
    b->vy += 0x2000;
    b->y += b->vy + b->vx;
    int32_t size = w0_s32(obj, FLAKE_SIZE) + 0xC000;
    w0_set32(obj, FLAKE_SIZE, size);
    w0_set16(obj, FLAKE_TIME, (int16_t)(time + 0x200));
    w0_set16(obj, FLAKE_ROLL, (int16_t)(w0_s16(obj, FLAKE_ROLL) - 0x400));
    if (!stage_drawing(sp))
        return;
    mtx_push(&sp->ms);
    mtx_translate(&sp->ms, b->x, b->y, b->z);
    mtx_rot_y(&sp->ms, w0_s16(obj, FLAKE_TIME));
    mtx_rot_z(&sp->ms, (int16_t)(w0_s16(obj, FLAKE_ROLL) + 0x4000));
    mtx_scale(&sp->ms, size, size, size);
    stage_draw_model(sp, FLAKE_MODEL, 256, b->gouraud);
    mtx_pop(&sp->ms);
}

/* 0x06040F48 */
static void flake_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    obj->b.gfx = 0x060BBD58u;
    w0_set16(obj, FLAKE_TIME, 120);
    w0_set32(obj, FLAKE_SIZE, 8 << 16);
    obj->b.work16 = 0x80;
    obj->handler = flake_handler;
    obj->handler_id = 0x06040F70u;
}

/* 0x06040E84: a flake every 8 ticks, somewhere on a 255-unit square. */
static void flurry_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    const struct obj_body *b = &obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, obj) || (sp->gs.tick_count & 7u))
        return;
    struct obj_node *flake = stage_spawn(sp, OBJ_LIST_EFFECT, flake_init_handler, 0x06040F48u);
    if (!flake)
        return;
    int32_t x = ((int32_t)(stage_math_rand(sp) & 0xFFu) - 127) * 65536;
    int32_t z = ((int32_t)(stage_math_rand(sp) & 0xFFu) - 127) * 65536;
    int32_t s, c;
    math_sincos_fx(b->rot_z, &s, &c);
    int32_t y = -math_fxmul(x, s);
    x = math_fxmul(x, c);
    math_sincos_fx(b->rot_y, &s, &c);
    flake->b.x = b->x + math_fxmul(x, c) - math_fxmul(z, s);
    flake->b.y = b->y + y;
    flake->b.z = b->z + math_fxmul(z, c) + math_fxmul(x, s);
    flake->b.vx = 0x20000 + (int32_t)(stage_math_rand(sp) & 0x7FFFu);
    flake->b.rot_y = b->rot_y;
    flake->b.rot_z = b->rot_z;
}

/* 0x06040E74 */
static void flurry_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    obj->b.gfx = 0x06040E74u;
    obj->handler = flurry_handler;
    obj->handler_id = 0x06040E84u;
}

void object_textures(const struct stage_play *sp, void (*upload)(const struct tex_entry *))
{
    static const uint16_t sprites[][2] = { { 14, 26 }, { 88, 94 }, { 99, 118 } };
    static const uint16_t models[][2] = { { 218, 226 }, { 251, 256 } };
    for (unsigned i = 0; i < 3; i++)
        for (unsigned id = sprites[i][0]; id <= sprites[i][1] && id <= sp->tex.n_sprite; id++)
            upload(&sp->tex.sprite[id - 1]);
    for (unsigned i = 0; i < 2; i++)
        for (unsigned id = models[i][0]; id <= models[i][1] && id <= sp->tex.n_model; id++)
            upload(&sp->tex.model[id - 1]);
    if (sp->gs.stage == 2 && sp->tex.n_model >= 502)
        upload(&sp->tex.model[502 - 1]);        /* the flakes */
}

int object_bind(struct obj_node *obj)
{
    switch (obj->handler_id) {
    case 0x06040E74u: obj->handler = flurry_init_handler; return 1;
    default: return 0;
    }
}
