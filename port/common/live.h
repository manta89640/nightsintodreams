/* Additional stage objects, scoring and presentation for single-player flight. */
#ifndef PORT_COMMON_LIVE_H
#define PORT_COMMON_LIVE_H

#include <stdint.h>
#include "model.h"
#include "obj.h"

struct stage_play;
struct obj_node;
struct obj_body;
struct stage_files;

enum live_status { LIVE_OFF, LIVE_PLAYING, LIVE_PAUSED, LIVE_NIGHT_OVER, LIVE_CLEAR };
enum live_event { LIVE_ENEMY, LIVE_BREAK, LIVE_HIT, LIVE_BOOST, LIVE_LOOP };

/* How a dream ended, for the screen after it. */
struct dream_result {
    enum { DREAM_GOING, DREAM_NIGHT_OVER, DREAM_CLEAR } end;
    uint8_t stage, mares_done;
    uint32_t mare_points[4];     /* of the mares done */
    uint32_t total;              /* and those of the mare that was being played */
};
void dream_result(const struct stage_play *sp, struct dream_result *out);

struct live_burst {
    int32_t x, y, z;
    int16_t radius;
    uint8_t age, kind;
};

struct live_state {
    enum live_status status;
    unsigned rings, enemies;
    uint16_t held, pending, acrobat_ticks, tricks, attract_ticks;
    uint8_t invulnerable, next_burst;
    uint8_t panel;               /* the counts are on a second screen (panel.h) */
    struct live_burst bursts[12];
    struct dyn_tex_slot slots[20];
};

/* The three placement handlers in each PRG overlay. Animation scripts
 * and frame parts are big-endian data in that same overlay. */
enum enemy_motion { SWOOP, HOVER, HOP, GRAB, STRIKE, CHASE };
struct enemy_type { uint16_t init, gfx; uint8_t frames, motion; };
const struct enemy_type *enemy_type_for(unsigned stage, uint32_t handler);
uint32_t enemy_script(const struct stage_play *sp, const struct enemy_type *type, unsigned state);

/* Placement and collision offsets are relative to PRG_OVERLAY_BASE. */
enum prop_flags { PROP_SCALED = 1, PROP_FIXED_YAW = 2, PROP_FLOATING = 4, PROP_RAIL = 8 };
struct live_prop {
    uint16_t init, shape;
    uint32_t model;
    unsigned flags;
};
struct live_prop live_prop_for(unsigned stage, uint32_t handler);

/* Soft Museum's gates and cannons (museum.c): the handlers they go through, and the rows of
 * poses they bend along. */
enum museum_state {
    GATE_INIT = 0x060BDCCC, GATE_IDLE = 0x060BDCE4, GATE_HOLD = 0x060BDE46, GATE_RELEASE = 0x060BDE82,
    GATE_TRACK = 0x060BDF48,
    CANNON_IDLE = 0x060BDFE8, CANNON_PULL = 0x060BE1E8, CANNON_TURN = 0x060BE240,
    CANNON_WAIT = 0x060BE27C, CANNON_FIRE = 0x060BE2C2, CANNON_TRACK = 0x060BE350,
};

/* Start a dream at its opening, or at its Ideya Palace, already in flight. 0 if there is no such dream. */
int stage_start_live(struct stage_play *sp, const struct stage_files *files, uint8_t stage);
int stage_start_in_flight(struct stage_play *sp, const struct stage_files *files, uint8_t stage);
void live_input(struct stage_play *sp, uint32_t held, uint32_t pressed);
void live_tick(struct stage_play *sp);
void materials_handler(struct obj_sys *sys, struct obj_node *obj, void *user);
void live_event(struct stage_play *sp, enum live_event kind, const struct obj_body *b);
/* The textures of the rings, sparks, the Capture and what it gives up, which demos draw too. */
void object_textures(const struct stage_play *sp, void (*upload)(const struct tex_entry *));
void live_textures(const struct stage_play *sp, void (*upload)(const struct tex_entry *));
int stage_paraloop_hit(const struct stage_play *sp, const struct obj_node *obj, int32_t radius);
int stage_enemy_hit(struct stage_play *sp);
void capture_draw(struct stage_play *sp, const struct obj_node *obj);
/* palace.c: with the beam at the dream's end, if beam (its scale, 16.16). */
void palace_draw(struct stage_play *sp, const struct obj_node *obj, int32_t beam);
void live_scenery(struct stage_play *sp, const struct obj_node *o);
void enemy_spiral_start(struct obj_body *enemy, const struct obj_body *loop);
int enemy_spiral_step(struct obj_body *enemy);
#endif
