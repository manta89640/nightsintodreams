/* Course paths (path_eval, path_place_obj) and NiGHTS' flight on normal
 * stages. Positions and speeds are 16.16 fixed point.
 */
#ifndef PORT_COMMON_PLAYER_H
#define PORT_COMMON_PLAYER_H

#include <stdint.h>

#include "game.h"
#include "obj.h"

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
    uint16_t input_flags;  /* r12+14: low 4 bits set while steering */
    int32_t min_y;
    int32_t max_y;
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

void player_init_flight(struct player_flight_state *pf, struct obj_node *obj,
                        const struct path_table *pt, int8_t course,
                        int32_t course_pos, int32_t start_y);

/* One 60 Hz tick of flight from pad input.
 * NOT VERIFIED AGAINST THE GAME: the routines it calls are checked exactly,
 * but the glue (steering, dash, course advance, the height clamp, and their
 * order) was written for the port. The game's player update hasn't been
 * found yet. */
void player_flight_step(struct player_flight_state *pf, struct obj_node *obj,
                        const struct path_table *pt, const struct pad_state *pad);

#endif
