#include "fade.h"

#include "stage_internal.h"

/* work0, as in the game */
#define FADE_LEVEL  2
#define FADE_STEP   4
#define FADE_TICKS  6

static int16_t fade_step(struct obj_node *obj)
{
    int16_t level = (int16_t)(w0_s16(obj, FADE_LEVEL) + w0_s16(obj, FADE_STEP));
    w0_set16(obj, FADE_LEVEL, level);
    return level;
}

static void fade_count(struct obj_sys *sys, struct obj_node *obj)
{
    int16_t left = (int16_t)(w0_s16(obj, FADE_TICKS) - 1);
    if (left)
        w0_set16(obj, FADE_TICKS, left);
    else
        obj_free(sys, obj);
}

static void set_all(int16_t offset[3], int16_t level)
{
    offset[0] = offset[1] = offset[2] = level;
}

/* 0x06033142 */
static void fade_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    int16_t level = fade_step(obj);
    if (!sp->gs.draw_pass)
        set_all(sp->colour.a, level);
    fade_count(sys, obj);
}

/* 0x06033114 */
static void flash_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    int16_t level = fade_step(obj);
    if (!sp->gs.draw_pass)
        sp->colour.a[0] = sp->colour.a[1] = level;      /* not the blue */
    fade_count(sys, obj);
}

/* 0x0603D83E. It ends before its last step: the picture stays a little light. */
static void whitening_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    int16_t left = (int16_t)(w0_s16(obj, FADE_TICKS) - 1);
    if (!left) {
        obj_free(sys, obj);
        return;
    }
    w0_set16(obj, FADE_TICKS, left);
    set_all(sp->colour.a, fade_step(obj));
}

/* 0x06033218 */
static void backgrounds_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    sp->colour.select = OFFSET_B_BACKGROUNDS;
    set_all(sp->colour.b, fade_step(obj));
    fade_count(sys, obj);
}

static const struct fade_kind {
    uint32_t init_id, id;    /* the game's two handlers: one sets it up, the other runs it */
    obj_handler_fn run;
    int16_t level, step, ticks;
} kinds[] = {
    [FADE_OPENING]     = { 0x06032F74, 0x06033142, fade_handler, -0x100, 4, 0x40 },
    [FADE_START]       = { 0x06033034, 0x06033142, fade_handler, 0x100, -4, 0x40 },
    [FADE_CUT]         = { 0x06032F94, 0x06033142, fade_handler, -0x100, 8, 0x20 },
    [FADE_TO_BLACK]    = { 0x06032FB4, 0x06033142, fade_handler, 0, -2, 0x80 },
    [FADE_FLASH]       = { 0x060330F4, 0x06033114, flash_handler, 0x100, -0x20, 8 },
    [FADE_WHITENING]   = { 0x0603D82C, 0x0603D83E, whitening_handler, 0xFF, -0x10, 0x10 },
    [FADE_WHITE_OUT]   = { 0x06033054, 0x06033142, fade_handler, -1, 2, 0x80 },
    [FADE_LAST_BLOW]   = { 0x060330B4, 0x06033142, fade_handler, 0x100, -0x10, 0x10 },
    [FADE_BACKGROUNDS] = { 0x060331F6, 0x06033218, backgrounds_handler, 0, -4, 0x40 },
};

static void fade_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    for (unsigned i = 0; i < sizeof kinds / sizeof kinds[0]; i++) {
        const struct fade_kind *k = &kinds[i];
        if (obj->handler_id != k->init_id)
            continue;
        w0_set16(obj, FADE_LEVEL, k->level);
        w0_set16(obj, FADE_STEP, k->step);
        w0_set16(obj, FADE_TICKS, k->ticks);
        obj->handler = k->run;
        obj->handler_id = k->id;
        if (i == FADE_WHITENING)        /* falls through into the other */
            k->run(sys, obj, user);
        return;
    }
}

struct obj_node *spawn_fade(struct stage_play *sp, enum obj_list_id list, enum fade_id which)
{
    return stage_spawn(sp, list, fade_init_handler, kinds[which].init_id);
}
