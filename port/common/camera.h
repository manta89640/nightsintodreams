/* Angle helpers and the normal-stage chase camera (asm/game/0602FF50.s,
 * 06030098.s, 06031298.s). Angles are 16-bit, 0x10000 = a full turn.
 */
#ifndef PORT_COMMON_CAMERA_H
#define PORT_COMMON_CAMERA_H

#include <stdint.h>

#include "ground.h"
#include "mtx.h"
#include "obj.h"
#include "terrain.h"

/* Angle of the point (x, y) (0x06007C1C). x comes first, unlike C's atan2. */
int16_t math_atan2(int32_t x, int32_t y);

/* Moves *cur toward target by at most step (math_angle_step_toward,
 * 0x06031DFE). On reaching target returns the sign of the last move (-1 if
 * already there); otherwise 0. */
int math_angle_step_toward(int16_t *cur, int16_t target, int16_t step);

/* Integer square root, rounded down (math_sqrt, 0x06007CF0). */
uint32_t math_sqrt(uint32_t v);

/* 2D integer distance between (x0, z0) and (x1, z1) (math_dist2d, 0x06007D30). */
uint32_t math_dist2d(int16_t x0, int16_t z0, int16_t x1, int16_t z1);

/* The same for plain 32-bit values (func_06031DE0). */
int math_step_toward(int32_t *cur, int32_t target, int32_t step);

/* The camera object's fields and the statics at D_0602FF30..D_0602FF38.
 * Positions are 16.16. */
struct cam_state {
    int32_t x, y, z;         /* cam_obj+48, copied to GBR_CAM_X/Y/Z */
    int32_t focus_x, focus_y, focus_z; /* GBR_CAM_FOCUS_X/Y/Z */
    int16_t pitch;           /* cam_obj+22 */
    int16_t yaw;             /* cam_obj+24 */
    int16_t yaw_speed;       /* cam_obj+0: most yaw can turn per tick */
    int16_t dist;            /* cam_obj+2: 0x0100, or 0x0180 in 2P */
    uint8_t mode;            /* cam_obj+4: 1 = look at from a fixed point */
    uint8_t zoom_req;        /* cam_obj+6 */
    uint8_t zoom_state;      /* cam_obj+7 */
    int16_t lead_yaw;        /* cam_obj+12 */
    int16_t look_yaw;        /* cam_obj+14 */
    int16_t yaw_offset;      /* cam_obj+20 */
    int16_t pitch_offset;    /* cam_obj+28 */
    int32_t y_offset;        /* cam_obj+8 */
    int32_t aim_x, aim_y, aim_z; /* cam_obj+32..40: the point followed */
    int32_t smoothed_y;      /* cam_obj+44 */
    int32_t lead_vx;         /* D_0602FF30 */
    int32_t track_y;         /* D_0602FF34 */
    int32_t pitch_dist;      /* D_0602FF38 */
    int16_t sin_yaw, cos_yaw;     /* 2.14 */
    int16_t sin_pitch, cos_pitch; /* 2.14 */
    int16_t focal;           /* GBR_CAM_FOCAL */
    int16_t gbr_yaw;         /* GBR_CAM_YAW: yaw in mode 0, look_yaw in mode 1 */
    int16_t focus_yaw;       /* GBR_CAM_FOCUS_YAW */
    uint8_t stage;
    uint8_t y_smooth_flag;   /* cam_obj+5 */
    uint8_t aspect_mode;     /* D_060CB001: 0 = 4:3, 1 = 16:9, 2 = 1:1 */
    uint16_t flags;          /* GBR_CAM_FLAGS */
    uint32_t ctrl_flags;     /* D_0602FF48: bit 2 = look at fixed target, bit 3 = lock L/R */
    int32_t fixed_x, fixed_y, fixed_z; /* D_0602FF3C: camera position in mode 1 */
};

/* What the camera reads from the rest of the game besides its target. */
struct cam_world {
    const struct ground *ground;
    const uint8_t *nights;   /* 0NIGHTS, at 0x06004000, for height curves */
    uint32_t nights_size;
    uint8_t stage;
    int8_t demo_mode;        /* GBR_DEMO_MODE */
    uint16_t debug_flags;    /* GBR_DEBUG_FLAGS */
    uint16_t pad_trig;       /* GBR_PAD1_TRIG */
    int32_t look_x, look_y, look_z; /* active_cam_obj pos when ctrl_flags & 4 */
    /* The boss stages: */
    const struct obj_body *boss, *boss_look; /* cam_target_obj, D_0602FF4C */
    int8_t freeze;           /* GBR_FREEZE */
};

/* func_0602FF50 */
void cam_init(struct cam_state *cs, uint8_t stage, uint8_t two_player);

/* Height at course_pos on a piecewise-linear curve of big-endian s16 values
 * {y0, len, y1, len, ...}, ending with a negative len (func_06031BA4). */
int32_t cam_eval_height_curve(const uint8_t *curve_be, int32_t course_pos);

/* Per-stage flight camera target height (func_06031298 / func_06031BA4). */
int32_t cam_stage_height(struct cam_state *cs, const struct obj_node *target,
                         const struct cam_world *w);

/* One tick of the chase camera following `target` (func_06030344).
 * target_height_y is the height to track: from cam_eval_height_curve, or
 * target->b.y. Replaces the top of ms with the view matrix. ms and tcam may
 * be NULL. */
void cam_update_chase(struct cam_state *cs,
                      const struct obj_node *target,
                      int32_t target_height_y,
                      struct mtx_stack *ms,
                      struct terrain_cam *tcam);

/* One tick of the camera object's handler (func_06030344) following the
 * player, for a normal stage in one-player play. ms may be NULL. */
void cam_follow(struct cam_state *cs, const struct obj_node *target,
                const struct cam_world *w, struct mtx_stack *ms);

/* The camera object body and GBR_CAM_X..GBR_CAM_FLAGS as the game stores
 * them (big-endian), for tests; the target pointer at +16 is left 0. */
void cam_pack(const struct cam_state *cs, uint8_t body[80], uint8_t gbr_cam[52]);

void cam_fill_terrain_cam(const struct cam_state *cs, struct terrain_cam *tcam);

#endif
