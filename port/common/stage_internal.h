/* What the files of stage objects (stage.c, score.c, rings.c, capture.c, objects.c) share. */
#ifndef PORT_COMMON_STAGE_INTERNAL_H
#define PORT_COMMON_STAGE_INTERNAL_H

#include "stage.h"

/* ---- Game data by address ---- */

/* 0NIGHTS and PRG*P.BIN at their HWRAM addresses: the bytes from addr to the end
 * of its file, or NULL. */
const uint8_t *stage_data(const struct stage_play *sp, uint32_t addr, uint32_t *available);
const uint8_t *stage_mem(const struct stage_play *sp, uint32_t addr, uint32_t need);

/* ---- The game's helpers for its objects ---- */

/* obj_find_near_player (0x060172DE): 0 if the player is within rad, else -1. */
int stage_obj_near_player(const struct stage_play *sp, int32_t ox, int32_t oy, int32_t oz, int32_t rad);

/* The same, without the height. */
int stage_obj_near_player_2d(const struct stage_play *sp, int32_t ox, int32_t oz, int32_t rad);
/* func_06017440: is (dx, dz) shorter than the root of limit, in whole units? */
int near_2d(int32_t dx, int32_t dz, int32_t limit);
/* func_06031DE0: v, a step nearer to target. */
int32_t step_toward(int32_t v, int32_t target, int32_t step);
/* func_060267F8: the player held at the Ideya Capture. */
void player_capture_lock(struct stage_play *sp);

/* spr_anim_step (0x0601EF98): the next frame of a sprite script, (frame,
 * ticks) pairs ending in a negative frame. */
void spr_anim_step(const struct stage_play *sp, struct obj_node *obj, uint32_t script);

/* The two random numbers: the one the objects work out in place, and math_rand
 * (0x06007B96), which seeds the first with each number it gives. */
uint32_t stage_random(struct stage_play *sp);
uint32_t stage_math_rand(struct stage_play *sp);

/* Is this a tick that draws, with something to draw to? */
static inline int stage_drawing(const struct stage_play *sp)
{
    return sp->gs.draw_pass && sp->draw && sp->draw->zl;
}

/* Collected: the object's placement never comes back (until a lap does it). */
static inline void stage_mark_collected(struct stage_play *sp, const struct obj_node *obj)
{
    if (obj->spawn_slot)
        sp->spawn.slots[obj->spawn_slot - 1u].state = SPAWN_REMOVED;
}

/* The object fields kept as big-endian words in work0. */
static inline int16_t w0_s16(const struct obj_node *o, int off)
{
    return (int16_t)(((uint16_t)o->b.work0[off] << 8) | o->b.work0[off + 1]);
}

static inline void w0_set16(struct obj_node *o, int off, int16_t v)
{
    o->b.work0[off] = (uint8_t)((uint16_t)v >> 8);
    o->b.work0[off + 1] = (uint8_t)v;
}

static inline int32_t w0_s32(const struct obj_node *o, int off)
{
    return (int32_t)(((uint32_t)(uint16_t)w0_s16(o, off) << 16) | (uint16_t)w0_s16(o, off + 2));
}

static inline void w0_set32(struct obj_node *o, int off, int32_t v)
{
    w0_set16(o, off, (int16_t)((uint32_t)v >> 16));
    w0_set16(o, off + 2, (int16_t)v);
}

/* A new object on a list, or NULL when the pool is empty. */
static inline struct obj_node *stage_spawn(struct stage_play *sp, enum obj_list_id list,
                                           obj_handler_fn handler, uint32_t handler_id)
{
    int failed;
    struct obj_node *n = obj_alloc(&sp->gs.objs, list, &failed);
    if (failed)
        return NULL;
    n->handler = handler;
    n->handler_id = handler_id;
    return n;
}

/* ---- Drawing (scenery.c) ---- */

/* poly_draw_model_color: the model at a game address, with the top matrix, culled by
 * its radius times radius_scale (8.8). */
void stage_draw_model(struct stage_play *sp, uint32_t addr, int radius_scale, uint16_t shading);
/* poly_draw_model, which has no radius, with other points. */
void stage_draw_model_points(struct stage_play *sp, uint32_t addr, uint16_t shading, const uint8_t *points);
/* spr_draw_billboard: the object's sprite where it is. */
void stage_draw_billboard(struct stage_play *sp, struct obj_body *b);
/* spr_draw_billboard_unscaled: the object's sprite at the top matrix, not turned or scaled by it. */
void stage_draw_billboard_unscaled(struct stage_play *sp, struct obj_body *b);

/* The tests can watch what is drawn, with the top matrix: a model and its points, or a
 * billboard's frames and frame. */
extern void (*stage_draw_trace)(const struct stage_play *sp, uint32_t addr, unsigned frame,
                                const uint8_t *points, unsigned size);

/* ---- score.c ---- */

/* func_0601A2BC: base points, times the links so far, times mult. The link goes
 * on, and number 5's next sound is a note higher. */
void score_link(struct stage_play *sp, int base, int mult);
/* func_0601A27C: base times mult, outside any link. */
void score_add(struct stage_play *sp, int base, int mult);
/* func_0601A520: the same, shown bigger. */
void score_bonus(struct stage_play *sp, int base, int mult);
/* func_0601A294: a link worth nothing by itself. */
void score_link_only(struct stage_play *sp);

void score_init(struct stage_play *sp);
/* 0x06019EAE, on the manager list: the link's time and the popups' queue run down. */
void score_handler(struct obj_sys *sys, struct obj_node *obj, void *user);
/* 0x0601B74C, on the manager list: the time bonus and what else follows from
 * the last tick's score.event. */
void mare_events_handler(struct obj_sys *sys, struct obj_node *obj, void *user);
/* func_0603E74E: the mare is done; its points are kept and the next one starts at 0. */
void score_next_mare(struct stage_play *sp);

/* ---- capture.c ---- */

/* The mare's Ideya Capture; at_once, without its coming. 0 if there is none. */
int spawn_capture(struct stage_play *sp, unsigned mare, int at_once);

/* ---- rings.c ---- */

/* Gives a placed ring, star ring or acrobat ring its handler; 0 if it is none. */
int ring_bind(struct obj_node *obj);

/* ---- objects.c ---- */

/* The same for the standard objects. */
int object_bind(struct obj_node *obj);

#endif
