/* Course paths (path_eval, path_place_obj), terrain height sampling
 * (func_0601030C), normal-stage demo setup (func_0602E51E / func_06021E2A),
 * and NiGHTS' per-frame flight update (func_060225E0 / func_06022774).
 * Positions and speeds are 16.16 fixed point.
 */
#ifndef PORT_COMMON_PLAYER_H
#define PORT_COMMON_PLAYER_H

#include <stdint.h>

#include "anim.h"
#include "camera.h"
#include "game.h"
#include "mtx.h"
#include "obj.h"

/* Where the game loads PRG1P..PRG6P and GRD*.BIN. */
#define PRG_OVERLAY_BASE 0x060B0000u
#define GRD_LWRAM_BASE   0x00200000u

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

/* Flight fields of the player work structs (r12 and r13 in 06021E28.s). */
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
    int32_t min_y;
    int32_t max_y;
};

/* Full normal-flight player state mirroring r12 (D_06021A3C), r13 (D_06021A7C),
 * play_state+7 (boost gauge), and D_060226AA (sampled analog pad). */
struct player_state {
    /* r12 fields */
    uint8_t mode;          /* r12+0: 0 = normal flight, 4 = child, 8 = fast turn, 24 = acroloop */
    uint8_t flags;         /* r12+1: bit3=free flight, bit4=move lock, bit5=input lock, bit7=no drill */
    int8_t dash_state;     /* r12+2: 0 = normal, >0 = drill-dash, <0 = no-gauge dash */
    uint8_t steer_lock;    /* r12+3 */
    uint8_t trigger_bits;  /* r12+4: L/R trigger pose index (0..3) */
    uint8_t hit_cooldown;  /* r12+5 */
    uint8_t dash_timer;    /* r12+7: ticks until next boost gauge decrement (30) */
    int8_t morph_id;       /* r12+9 */
    uint8_t morph_timer;   /* r12+10 */
    uint8_t flip_timer;    /* r12+12 */
    int8_t flip_speed;     /* r12+13 */
    uint16_t held;         /* r12+14 */
    uint16_t trig;         /* r12+16 */
    int16_t motion_wait;   /* r12+28: -1 = none */
    uint32_t trick_state;  /* r12+60 */

    /* r13 fields */
    uint8_t boost_timer;   /* r13+0 */
    uint8_t head_height;   /* r13+2 (default 34) */
    int16_t pitch_ang;     /* r13+8 */
    int16_t inertia_ang;   /* r13+10 */
    int16_t prev_yaw;      /* r13+12 */
    int16_t yaw_bank;      /* r13+14 */
    int16_t prev_roll;     /* r13+16 */
    int16_t roll_bank;     /* r13+18 */
    int32_t vel_extra;     /* r13+32 */
    int32_t grav_y;        /* r13+36 */
    int32_t thrust;        /* r13+40 */
    int32_t inertia;       /* r13+44 */
    uint8_t trig_hold[2];  /* r13+52..53: R/L trigger hold counters */
    uint32_t flight_flags; /* r13+56 */

    /* External game state read/written by the player update */
    uint8_t analog_buf[5]; /* D_060226AA: pad_type + analog[0..3] */
    uint8_t boost_gauge;   /* play_state+7 (starts at 40) */
    int32_t push_vx;       /* GBR_PUSH_VX */
    int32_t push_vy;       /* GBR_PUSH_VY */
    uint8_t stage;         /* GBR_STAGE */
    int8_t freeze;         /* GBR_FREEZE */

    struct anim_state anim;
};

/* Runtime context passed as `user` through obj_run_list for a normal stage. */
struct stage_play_ctx {
    struct game_state *gs;
    struct player_state *player;
    struct cam_state *cam;
    struct obj_node *player_obj;
    struct obj_node *cam_obj;
    const struct path_table *path;
    const uint8_t *grd_buf;
    uint32_t grd_size;
    const uint8_t *anim_dir;
    const uint8_t *plmot;
    uint32_t plmot_size;
    struct mtx_stack *mtx;
    struct terrain_cam *tcam;
    int32_t cam_height_y;  /* height passed to cam_update_chase */
    int use_player_y_for_cam;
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

/* Samples floor and ceiling height from GRD*.BIN at (x, z) (func_0601030C /
 * func_060104EC). If grd_buf is NULL, returns the stub (1, 0x1E000000). */
void player_terrain_height(const uint8_t *grd_buf, uint32_t grd_size,
                           int32_t x, int32_t z,
                           int32_t *out_floor, int32_t *out_ceil);

/* Sets obj->b.vx (speed along the course) and vy from thrust, drift, gravity
 * and any push (func_06024612). */
void player_step_velocity(struct player_flight_state *pf, struct obj_node *obj);

/* Initializes player_obj and player_state for normal-stage flight
 * (func_06021E2A + func_060220A4 + lbl_0602E6E4). */
void player_init_normal(struct player_state *ps, struct obj_node *obj,
                        const struct path_table *pt, uint8_t stage,
                        int32_t start_y);

/* Per-frame player handler (func_060225E0 -> func_06022774 normal flight). */
void player_update(struct player_state *ps, struct obj_node *obj,
                   const struct path_table *pt, const struct pad_state *pad,
                   const uint8_t *grd_buf, uint32_t grd_size,
                   const uint8_t *anim_dir, const uint8_t *plmot,
                   uint32_t plmot_size);

/* Object handlers installed on obj_list_core by stage_demo_init. */
void stage_cam_obj_handler(struct obj_sys *sys, struct obj_node *obj, void *user);
void stage_player_obj_handler(struct obj_sys *sys, struct obj_node *obj, void *user);

/* Sets up a normal stage for DEMO playback (func_0602E51E + lbl_0602E6E4 +
 * func_0602FF50 + func_06021E2A + func_0602B5CC): allocates cam_obj and
 * player_obj on obj_list_core with their real handlers, initializes the stage
 * timer, boost gauge, and DEMO buffer. */
void stage_demo_init(struct stage_play_ctx *ctx, uint8_t stage,
                     const uint8_t *demo_buf, uint32_t demo_size,
                     int32_t start_y);

#endif
