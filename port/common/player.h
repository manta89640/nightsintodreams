/* The player (asm/game/06021E28.s): course paths, the child on foot (game
 * mode 4 of the player, before the dream's start) and NiGHTS' flight.
 * Positions and speeds are 16.16 fixed point; angles 0x10000 to a turn.
 */
#ifndef PORT_COMMON_PLAYER_H
#define PORT_COMMON_PLAYER_H

#include <stdint.h>

#include "anim.h"
#include "game.h"
#include "ground.h"
#include "obj.h"
#include "tex.h"

/* Where the game loads PRG1P..PRG6P. */
#define PRG_OVERLAY_BASE 0x060B0000u

struct path_table {
    const uint8_t *prg_buf;    /* PRG*P.BIN */
    uint32_t prg_size;
    uint32_t prg_base;         /* PRG_OVERLAY_BASE */
    uint32_t course_list_addr; /* from path_stage_course_addr */
    uint16_t branch_flags;     /* D_06018CBC: which course branches are taken */
};

struct path_sample {
    int32_t x;
    int32_t z;
    int16_t yaw;
    int8_t course;
    int32_t course_pos;
};

/* Inputs and outputs of func_06024612, the flight velocity. */
struct player_flight_state {
    uint8_t boost_timer;   /* r13+0 */
    int16_t pitch_ang;     /* r13+8: flight direction */
    int16_t inertia_ang;   /* r13+10: direction of the drift */
    int32_t thrust;        /* r13+40 */
    int32_t inertia;       /* r13+44: drift speed */
    int32_t grav_y;        /* r13+36: builds up while thrust is low */
    int32_t push_vx;       /* GBR_PUSH_VX: one-tick impulse */
    int32_t push_vy;       /* GBR_PUSH_VY */
    uint16_t input_flags;  /* r12+14: held buttons + low 4 direction bits */
};

/* Player modes (r12+0), indexing the table at 0x0602274C. */
#define PLAYER_MODE_FLIGHT 0
#define PLAYER_MODE_CHILD  4

/* Bits of player_state.flags (r12+1). */
#define PLAYER_FREE_FLIGHT 0x08u  /* move in x/z, not along the course */
#define PLAYER_MOVE_LOCK   0x10u
#define PLAYER_INPUT_LOCK  0x20u

/* The player's two work blocks: r12 (D_06021A3C) and r13 (D_06021A7C) in the
 * game. Comments give each field's offset in its block. */
struct player_state {
    /* r12 */
    uint8_t mode;          /* +0: PLAYER_MODE_* */
    uint8_t flags;         /* +1 */
    int8_t dash;           /* +2: flight: dash buttons | 1; child: jump timer */
    uint8_t steer_lock;    /* +3 */
    uint8_t trigger_pose;  /* +4: L/R pose index */
    uint8_t hit_cooldown;  /* +5 */
    uint8_t jump_kind;     /* +6: 64 at init; the child sets 4 on a jump */
    uint8_t dash_timer;    /* +7 */
    int8_t action;         /* +8: child: 0 on the ground, >0 in the air */
    uint8_t flip_timer;    /* +12 */
    int8_t flip_speed;     /* +13 */
    uint16_t held;         /* +14: buttons; low 4 bits = direction */
    uint16_t trig;         /* +16 */
    int16_t motion_wait;   /* +28: input stays locked until this motion, or -1 */
    int32_t walk_phase;    /* +52: child: running cycle, 0..0xFFFF */
    int32_t r12_56;        /* +56: 0xFFE00000 */
    uint32_t trick;        /* +60 */
    struct anim_state anim; /* +9..+11, +22..+26, +30; pose = obj+16 */
    uint8_t pad_type;      /* D_060226AA: the pad as last read */
    uint8_t analog[4];

    /* r13 */
    uint8_t boost_timer;   /* +0 */
    uint8_t head_height;   /* +2: 34 */
    int16_t heading;       /* +4: child: slope angle under foot */
    uint16_t surface;      /* +6: child: class of the ground underfoot */
    int16_t pitch_ang;     /* +8 */
    int16_t inertia_ang;   /* +10 */
    int16_t prev_yaw;      /* +12 */
    int16_t yaw_bank;      /* +14 */
    int16_t prev_roll;     /* +16 */
    int16_t roll_bank;     /* +18 */
    int32_t vel_extra;     /* +32 */
    int32_t grav_y;        /* +36 */
    int32_t thrust;        /* +40: child: running speed */
    int32_t inertia;       /* +44 */
    uint8_t face[4];       /* +48: face texture animation: wanted, playing,
                              step, ticks left (func_0602B226) */
    uint8_t trig_hold[2];  /* +52 */
    uint32_t flight_flags; /* +56 */
};

/* What the player reads from the rest of the game. */
struct player_world {
    struct game_state *gs;
    const struct path_table *path;
    const struct ground *ground;
    const uint8_t *anim_dir;     /* D_06029ED4 in 0NIGHTS */
    const uint8_t *plmot;        /* PLMOT.BIN */
    uint32_t plmot_size;
    const uint8_t *nights;       /* 0NIGHTS, for the game's tables */
    uint32_t nights_size;
    int16_t cam_yaw;             /* the camera object's yaw (cam_obj+24) */
    uint8_t *dash_stock;         /* play_state[7]: boost bars available */
    const struct gmem *mem;      /* model data: 0NIGHTS, PCOMH, RD*PH, the morph buffers */
    struct anim_morph *morph;    /* NiGHTS' morph buffers, shared by every NiGHTS */
    struct tex_state *tex;       /* the face animation picks textures in it */
};

/* The course list address in PRG*P for normal stages 0, 2, ..., 10
 * (D_06018ECC), or 0. */
uint32_t path_stage_course_addr(uint8_t stage);

/* Position and heading at course_pos on a course (0x06018EB4). */
void path_eval(const struct path_table *pt, int8_t course, int32_t course_pos,
               struct path_sample *out);

/* Moves obj to its course_pos, crossing into the next course if needed
 * (0x06018E8C). */
void path_place_obj(const struct path_table *pt, struct obj_node *obj);

/* Sets obj->b.vx (speed along the course) and vy from thrust, drift, gravity
 * and any push (func_06024612). */
void player_step_velocity(struct player_flight_state *pf, struct obj_node *obj);

/* Fills the work blocks and object for the stage loader's player
 * (func_06021E2A via func_060220A4, as game mode 13 runs it). */
void player_init(struct player_state *ps, struct obj_node *obj,
                 const struct player_world *w);

/* func_060220A4: clears the work blocks and the object's motion for a new
 * player-type object. */
void player_reset(struct player_state *ps, struct obj_node *obj);

/* func_06024BE0: what every player-type object does each tick after its
 * form's update: timers, NiGHTS' morph, the face. */
void player_common(struct player_state *ps, struct obj_node *obj,
                   const struct player_world *w);

/* Switch from child to NiGHTS when entering the Ideya Palace (func_06026880). */
void player_enter_flight(struct player_state *ps, struct obj_node *obj,
                         const struct player_world *w,
                         int32_t course_pos, int8_t course, int32_t y);

/* The player's object handler (func_060225E0). */
void player_update(struct player_state *ps, struct obj_node *obj,
                   const struct player_world *w);

/* The work blocks as the game stores them (big-endian), for tests. */
void player_pack(const struct player_state *ps, uint8_t r12[64], uint8_t r13[64]);

#endif
