/* Exact integer C port of Saturn course-path evaluation (path_eval 0x06018EB4,
 * path_place_obj 0x06018E8C) and NiGHTS normal-stage flight physics
 * (func_06024612, course advancement, steering, dash, and height clamping).
 */
#ifndef PORT_COMMON_PLAYER_H
#define PORT_COMMON_PLAYER_H

#include <stdint.h>

#include "game.h"
#include "obj.h"

/* Course table base addresses in PRG1P..PRG6P (loaded at 0x060B0000). */
#define PRG_OVERLAY_BASE 0x060B0000u

struct path_table {
    const uint8_t *prg_buf;    /* PRG*P.BIN bytes */
    uint32_t prg_size;
    uint32_t prg_base;         /* 0x060B0000 for stages 0,2,4,6,8,10 */
    uint32_t course_list_addr; /* D_06018ECC[stage] */
    uint16_t branch_flags;     /* *(uint16_t *)D_06018CBC */
};

struct path_sample {
    int32_t x;
    int32_t z;
    int16_t yaw;
    int8_t course;
    int32_t course_pos;
};

/* Mirrors NiGHTS flight work structs (r12 and r13 in 06021E28.s). */
struct player_flight_state {
    uint8_t boost_timer;   /* @(0, r13): remaining boost ticks */
    int16_t pitch_ang;     /* @(8, r13) / @(4, r1): flight pitch/direction angle */
    int16_t inertia_ang;   /* @(10, r13): drift/inertia direction angle */
    int32_t thrust;        /* @(40, r13): forward thrust speed (16.16) */
    int32_t inertia;       /* @(44, r13): coasting/inertia speed (16.16) */
    int32_t grav_y;        /* @(36, r13): vertical gravity/bias term */
    int32_t push_vx;       /* GBR_PUSH_VX (+576) */
    int32_t push_vy;       /* GBR_PUSH_VY (+580) */
    uint16_t input_flags;  /* @(14, r12): directional/dash bits */
    int32_t min_y;         /* floor clamp (16.16) */
    int32_t max_y;         /* ceiling clamp (16.16) */
};

/* Return the PRG*P.BIN course_list_addr (from D_06018ECC) for normal stages
 * 0, 2, 4, 6, 8, 10 (returns 0 for other stages). */
uint32_t path_stage_course_addr(uint8_t stage);

/* Exact port of path_eval (0x06018EB4 / func_0601935C): evaluates course
 * position `course_pos` on `course` without modifying any object. */
void path_eval(const struct path_table *pt, int8_t course, int32_t course_pos,
               struct path_sample *out);

/* Exact port of path_place_obj (0x06018E8C / func_06019194): updates
 * obj->b.{course, course_pos, x, z, rot_y} along the stage course. */
void path_place_obj(const struct path_table *pt, struct obj_node *obj);

/* Exact port of func_06024612: integrates thrust, drag, pitch gravity,
 * inertia, and push impulse into obj->b.vx and obj->b.vy. */
void player_step_velocity(struct player_flight_state *pf, struct obj_node *obj);

/* Initialize player object and flight state on a course. */
void player_init_flight(struct player_flight_state *pf, struct obj_node *obj,
                        const struct path_table *pt, int8_t course,
                        int32_t course_pos, int32_t start_y);

/* Advance NiGHTS one 60Hz tick along the course from pad1 input:
 * steering, dash boost, velocity integration, course_pos/y update, and
 * path_place_obj.
 * NOT YET VERIFIED AGAINST THE GAME: the steps it calls (func_06024612,
 * path_place_obj, the atan and angle helpers) are exact, but the glue between
 * them (steering and dash rules, course advance, the 0x00100000-0x04000000
 * height clamp, their order) is a stand-in, not a port of the game's player
 * update, which has yet to be found and ported. */
void player_flight_step(struct player_flight_state *pf, struct obj_node *obj,
                        const struct path_table *pt, const struct pad_state *pad);

#endif
