/* The enemies of the six dreams: what enemies.c, for those of several dreams, and
 * dream_enemies.c, for those of one, share. */
#ifndef PORT_COMMON_ENEMIES_H
#define PORT_COMMON_ENEMIES_H

#include "alife.h"
#include "stage_internal.h"

#define UNITS(n) ((int32_t)(n) * 65536)
#define FLIPPED 0x40u               /* draw_flags: drawn facing right */
#define HELD 2u                     /* draw_flags: NiGHTS has hold of it */
#define DASHED 4u                   /* draw_flags: NiGHTS has dashed into it */

enum enemy_motion {
    /* of several dreams */
    SWOOP,      /* flies to and fro, and spits at the player */
    GRAB,       /* walks, springs at the player and carries NiGHTS down */
    STRIKE,     /* floats, comes near and swings at the player */
    CHASE,      /* flies along with the player, then spins at them */
    /* of one */
    HOVER,      /* Spring Valley's: swells up, pushes the player off and bursts into spores */
    HOP,        /* Frozen Bell's snowman */
    CIRCLED,    /* Mystic Forest's: eight lights go round it, which it gathers and throws */
    JUGGLE,     /* Splash Garden's: three balls go round it */
    LURE,       /* Soft Museum's: holds out a chip, and drops on who comes for it */
    DANGLE,     /* Stick Canyon's: a second one hangs from it, with sparks between them */
};

/* What is the same wherever a type is placed: places are relative to its first handler. */
struct enemy_kind {
    int16_t tick, caught;           /* its handlers; caught 0: the same one goes on */
    uint8_t scripts;                /* how many */
    uint8_t caught_script;
    uint16_t with_prey;             /* those only for hunting and eating Nightopians, a bit each */
    int16_t tumble, stunned;        /* scripts from there on, relative to that one */
    uint8_t senses, life;
    obj_handler_fn init, run;
};

#define PLAIN_ENDS 0x8000u          /* plain: caught, thrown and stunned look the same */

struct enemy_type {
    uint16_t init, gfx, scripts;    /* its first handler, sprites and scripts' table, from PRG_OVERLAY_BASE */
    uint8_t motion, species;
    uint16_t gouraud;               /* once knocked away */
    uint16_t plain;                 /* scripts done without if stage_play.plain_enemies, a bit each */
};

extern const struct enemy_kind enemy_kinds[];

const struct enemy_type *enemy_type_for(unsigned stage, uint32_t handler);
/* The script of a state: the first one's instead, for those done without. */
uint32_t enemy_script(const struct stage_play *sp, const struct enemy_type *type, unsigned state);

/* Which it is; and its handlers. */
const struct enemy_type *enemy_type_of(const struct stage_play *sp, const struct obj_node *obj);
/* Takes the mare out of a placement's roll. */
uint8_t enemy_take_mare(struct obj_node *obj);
/* What all begin with: sprites, scale, shading and record, and the handler for the ticks after. */
void enemy_begin(struct stage_play *sp, struct obj_node *obj);

/* The object is freed, with its record. */
void enemy_free(struct stage_play *sp, struct obj_node *obj);
/* Is its place out of the window for good? Then it is freed. */
int enemy_left_behind(struct stage_play *sp, struct obj_node *obj);
/* Is it not its mare's time? If that is over, it is freed. */
int enemy_not_now(struct stage_play *sp, struct obj_node *obj, int mare);
/* Is the player more than 256 units away, whatever the height? */
int enemy_far(const struct stage_play *sp, const struct obj_node *obj);

/* A paraloop round it: it spirals in from here on. 0 if there is none. */
int enemy_loop(struct stage_play *sp, struct obj_node *obj);
/* A tick of that; 0 once it is over: 200 points, and the object is free. */
int enemy_spiral(struct stage_play *sp, struct obj_node *obj);
/* What it does with each: the place, spin and scale round the loop (0x0603C4E2, 0x0603C594). */
void enemy_spiral_start(struct obj_body *b, const struct obj_body *loop);
int enemy_spiral_step(struct obj_body *b);
/* func_0603C724: NiGHTS has dashed into it. It flies off and lies stunned: 200 points. */
void enemy_knock(struct obj_sys *sys, struct stage_play *sp, struct obj_node *obj);

/* May an enemy hurt the player now: NiGHTS, not hurt already or just after it? */
int enemy_may_hurt(const struct stage_play *sp);
/* The player's own speed turned round, at this much: thrown back from where they came. */
void enemy_throw_back(struct stage_play *sp, int32_t speed);
/* How far it is to the player along the course (func_06018D60). */
int32_t enemy_player_dist(const struct stage_play *sp, const struct obj_node *obj);

/* Does it have hold of a Nightopian, or see one; and is it hungry: not at its best? */
int enemy_has_prey(const struct alife *a);
int enemy_sees_prey(const struct alife *a);
int enemy_hungry(const struct alife *a);
/* It turns to the one it has, and at the end of it is the better for it. 0 while it lasts, 1
 * after it, 2 once it is at its best. */
enum { EATING, EATEN, FULL };
int enemy_eat(struct obj_node *obj, struct alife *a, int ticks_left);

/* Into another state: the number is kept times four at obj+4, the ticks at obj+6. */
void enemy_state(struct obj_node *obj, unsigned state, int ticks);
static inline unsigned enemy_state_of(const struct obj_node *obj) { return obj->b.work0[4] / 4u; }
/* A tick less; what is left. */
int enemy_count_down(struct obj_node *obj);

/* Keeps y this far from the ceiling and the ground: -1 or 1 if it had to. */
int enemy_keep_clear(const struct stage_play *sp, struct obj_node *obj, int32_t *y, int32_t clearance);
/* The course, the ground, the record and the picture, for those that face the way they fly. */
void enemy_place_and_draw(struct stage_play *sp, struct obj_node *obj, int32_t clearance);
/* The sprite where it is, whatever its scale. */
void enemy_draw_unscaled(struct stage_play *sp, struct obj_body *b);

/* Another object, as a number in one of an object's fields: 0 for none. */
int32_t enemy_ref(const struct stage_play *sp, const struct obj_node *obj);
struct obj_node *enemy_deref(struct stage_play *sp, int32_t ref);

/* Do any sprites of what it throws and the like want textures too? (dream_enemies.c) */
void dream_enemy_textures(const struct stage_play *sp, const struct enemy_type *type,
                          void (*upload)(const struct tex_entry *));

void hover_init(struct obj_sys *sys, struct obj_node *obj, void *user);
void hover_handler(struct obj_sys *sys, struct obj_node *obj, void *user);
void hopper_init(struct obj_sys *sys, struct obj_node *obj, void *user);
void hopper_handler(struct obj_sys *sys, struct obj_node *obj, void *user);
void circled_init(struct obj_sys *sys, struct obj_node *obj, void *user);
void circled_handler(struct obj_sys *sys, struct obj_node *obj, void *user);
void juggler_init(struct obj_sys *sys, struct obj_node *obj, void *user);
void juggler_handler(struct obj_sys *sys, struct obj_node *obj, void *user);
void lurer_init(struct obj_sys *sys, struct obj_node *obj, void *user);
void lurer_handler(struct obj_sys *sys, struct obj_node *obj, void *user);
void dangler_init(struct obj_sys *sys, struct obj_node *obj, void *user);
void dangler_handler(struct obj_sys *sys, struct obj_node *obj, void *user);

#endif
