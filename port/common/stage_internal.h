/* What the files of stage objects (stage.c, score.c, rings.c, capture.c, objects.c) share. */
#ifndef PORT_COMMON_STAGE_INTERNAL_H
#define PORT_COMMON_STAGE_INTERNAL_H

#include "live.h"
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

#define CHIP_FRAMES 0x06013FCEu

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

/* Collected, but back on the next lap. */
static inline void stage_mark_consumed(struct stage_play *sp, const struct obj_node *obj)
{
    if (obj->spawn_slot)
        sp->spawn.slots[obj->spawn_slot - 1u].state = SPAWN_CONSUMED;
}

/* func_06017A98: the player against a solid object's shapes: -1 no contact, 0 a side,
 * 1 on top. The faces touched go to out_hit, if given. */
int solid_collide(struct stage_play *sp, struct obj_node *obj, uint32_t shapes, int32_t scale,
                  int32_t x, int32_t y, int32_t z, int32_t faces, int16_t rot_y, int16_t rot_z, int *out_hit);
/* NiGHTS' flight turned back the way it came. */
void reflect_flight(struct stage_play *sp);

/* func_060175BE: has the player crossed the plane across the local x axis, turned by yaw
 * and roll, since the last tick? lim holds what must hold of the player's place on it, in
 * units of the scale: z >= lim[0], y >= lim[1], z <= lim[2], y <= lim[3]; NULL takes the
 * whole plane. */
int stage_crossed_plane(const struct stage_play *sp, const struct obj_body *b, int32_t scale,
                        int16_t yaw, int16_t roll, const int16_t lim[4]);
/* func_0601762C: is the point p in a shape of something at o? 0 if so, or -1. */
int shape_contains_point(const uint8_t *shape, int32_t scale, int32_t ox, int32_t oy, int32_t oz,
                         int16_t rot_y, int16_t rot_z, int32_t px, int32_t py, int32_t pz);
/* func_060167E8: the object's boxes are part of the ground. */
void stage_add_solid(struct stage_play *sp, const struct obj_node *obj, const uint8_t *boxes);
/* func_0602543A: NiGHTS is hurt, unless hurt already or safe for a moment after it. */
void player_be_hurt(struct stage_play *sp);
/* The same, whatever they are doing. */
void player_hurt_begin(struct stage_play *sp);
int player_is_hurt(const struct stage_play *sp);
/* math_normalize2d (0x06007DC6): (x, y), 16.16, scaled to length 1. */
void stage_normalize2d(int32_t *x, int32_t *y);
/* func_060349D0: the unit vector along d (16.16), and |d| in whole units. */
uint32_t unit_vector(int32_t dx, int32_t dy, int32_t dz, int32_t out[3]);
/* func_06018B1E: is obj within sqrt(r2) units of the trail NiGHTS has drawn? Then that is
 * cut there, and the result -1. */
int stage_trail_cut(struct stage_play *sp, const struct obj_node *obj, int32_t r2);
/* func_060255C8: NiGHTS falls, and is the child again. */
void player_fall(struct stage_play *sp);
/* func_06026728: NiGHTS and the child pose at the end of a mare. */
void player_mare_clear(struct stage_play *sp);
/* 0x060221B0: NiGHTS appears, waiting in the palace. */
void spawn_companion(struct stage_play *sp);

/* ---- Drawing (scenery.c) ---- */

/* poly_draw_model_color: the model at a game address, with the top matrix, culled by
 * its radius times radius_scale (8.8). */
void stage_draw_model(struct stage_play *sp, uint32_t addr, int radius_scale, uint16_t shading);
/* poly_draw_model, which has no radius, with other points. */
void stage_draw_model_points(struct stage_play *sp, uint32_t addr, uint16_t shading, const uint8_t *points);
/* poly_draw_model_color with other points, their radius first. */
void stage_draw_model_posed(struct stage_play *sp, uint32_t addr, int radius_scale, uint16_t shading,
                            const uint8_t *points);
/* The same for the mirror image, under a mirroring matrix; points may be NULL. */
void stage_draw_model_mirrored(struct stage_play *sp, uint32_t addr, int radius_scale, uint16_t shading,
                               const uint8_t *points);
/* func_06041D08: the points of a model at a place in a row of poses, 16.16. A row is the
 * number of poses, then for each its models' points and how fast to go on from it. part is
 * which of the models, count its points (and radius); buf must hold them. */
const uint8_t *stage_morph_points(struct stage_play *sp, uint32_t row, int32_t at, unsigned part,
                                  unsigned count, uint8_t *buf);
/* spr_draw_billboard: the object's sprite at the top matrix, not turned by it. */
void stage_draw_sprite(struct stage_play *sp, struct obj_body *b);
/* The same where the object is. */
void stage_draw_billboard(struct stage_play *sp, struct obj_body *b);
/* spr_draw_billboard_unscaled: the object's sprite at the top matrix, not turned or scaled by it. */
void stage_draw_billboard_unscaled(struct stage_play *sp, struct obj_body *b);
/* The same with a table of frames of its own, of which it draws the first. */
void stage_draw_picture_unscaled(struct stage_play *sp, struct obj_body *b, const uint8_t *frames);

/* The tests can watch what is drawn, with the top matrix: a model and its points (frame 1
 * for a mirror image), or a billboard's frames and frame. */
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

/* ---- enemies.c ---- */

/* Gives a placed enemy of a dream its handler; 0 if it is none. */
int enemy_bind(const struct stage_play *sp, struct obj_node *obj);
/* The textures of all the dream's enemies, and of what they throw. */
void enemy_textures(const struct stage_play *sp, void (*upload)(const struct tex_entry *));

/* ---- items.c ---- */

int item_bind(struct obj_node *obj);
/* 0x06042868, 0x06042B70: a chip or star lying there; its drawing alone. */
void item_handler(struct obj_sys *sys, struct obj_node *obj, void *user);
void item_draw(struct stage_play *sp, struct obj_node *obj);
/* func_060429E0: a chip or star like src, flying to the player. */
void item_spawn_fly(struct stage_play *sp, struct obj_sys *sys, const struct obj_body *src);
/* func_0604131C: a chip springs out of something, any way round. */
/* The same for what a flower gives, starting closer. */
void item_throw(struct stage_play *sp, const struct obj_body *from, int star);
void item_spill(struct stage_play *sp, const struct obj_body *from);

/* func_06041384: up to 50 of the child's chips fly out. */
void item_spill_all(struct stage_play *sp);

/* ---- wind.c ---- */

int wind_bind(struct obj_node *obj);

/* ---- boosters.c ---- */

int booster_bind(struct obj_node *obj);
void booster_init(struct stage_play *sp);

/* ---- palace.c ---- */

int palace_bind(struct obj_node *obj);
/* func_0603D82C: the picture goes white, and clears. */
void spawn_whitening(struct stage_play *sp);
/* func_0603E4D0: the camera goes back out to its usual distance. */
void spawn_camera_out(struct stage_play *sp);

/* ---- night.c ---- */

#define TIME_LEFT_DREAM 0x0000EA24  /* D_0602F06C, even stages */

/* func_06034C4C: the alarm clock that comes for the child. */
void spawn_alarm_clock(struct stage_play *sp);
/* 0x06043A34: a spark where something was hit. */
void spawn_hit_spark(struct stage_play *sp, enum obj_list_id list, int32_t x, int32_t y, int32_t z);
/* func_0602C534, each tick: is the time up? */
void night_step(struct stage_play *sp);

/* ---- museum.c (stage 8) ---- */

int museum_bind(const struct stage_play *sp, struct obj_node *obj);
void museum_floor_init(struct stage_play *sp);
void museum_init(struct stage_play *sp);

/* ---- solids.c ---- */

int solid_bind(struct stage_play *sp, struct obj_node *obj);
/* 0x0603CF6C: a placed model that may turn. */
void placed_model_handler(struct obj_sys *sys, struct obj_node *obj, void *user);
void nights_solid_bounce(struct stage_play *sp, struct obj_node *obj, int r, int hit);
void prop_contact(struct stage_play *sp, struct obj_node *obj, uint32_t shapes, int32_t scale,
                  int16_t rot_y, int16_t rot_z, int stops_nights);

/* ---- objects.c ---- */

/* The same for the standard objects. */
int object_bind(const struct stage_play *sp, struct obj_node *obj);

/* 0x060330F4: the picture lights up for a moment. */
void spawn_flash(struct stage_play *sp);
/* func_06041A70: sparks from an object for a while. */
void spawn_burst(struct stage_play *sp, const struct obj_node *from, int ticks);
/* func_06043630: a piece of a broken object, from where src is; growth is how fast the
 * pieces' offsets from it grow a tick, 16.16. */
void spawn_fragment(struct stage_play *sp, const struct obj_body *src, const struct vec3 *offset,
                    uint32_t model, int32_t growth, int first);

/* ---- Switches (objects.c) and what they work (switched.c) ---- */
#define SWITCH_ON 4
int switched_bind(const struct stage_play *sp, struct obj_node *obj);
/* func_06043EF4: n words of shading at `shading`, t eighths of the way from `from` to `to`. */
void stage_blend_shading(struct stage_play *sp, unsigned shading, uint32_t to, uint32_t from, int n, unsigned t);

#endif
