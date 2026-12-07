/* Exact integer C port of Saturn math_atan2 (0x06007C1C),
 * math_angle_step_toward (0x06031DFE), and the normal-stage chase camera
 * (func_0602FF50, func_06030344, func_06030CA4, func_06031BA4).
 */
#ifndef PORT_COMMON_CAMERA_H
#define PORT_COMMON_CAMERA_H

#include <stdint.h>

#include "mtx.h"
#include "obj.h"
#include "terrain.h"

/* Exact port of math_atan2 (0x06007C1C): returns 16-bit angle of (x, y). */
int16_t sh2_atan2(int32_t x, int32_t y);

/* Exact port of math_angle_step_toward (0x06031DFE).
 * Steps *cur toward target by at most step; returns 1/-1 on arrival, 0 otherwise. */
int sh2_angle_step_toward(int16_t *cur, int16_t target, int16_t step);

/* Exact port of func_06031DE0 (32-bit step-toward). */
int sh2_step_toward_s32(int32_t *cur, int32_t target, int32_t step);

/* Mirrors camera object fields + static globals D_0602FF30..D_0602FF38. */
struct cam_state {
    int32_t x, y, z;         /* cam_obj+48/52/56 -> GBR_CAM_X/Y/Z */
    int32_t focus_x, focus_y, focus_z; /* GBR_CAM_FOCUS_X/Y/Z (+196..204) */
    int16_t pitch;           /* cam_obj+22 -> GBR_CAM_PITCH */
    int16_t yaw;             /* cam_obj+24 -> GBR_CAM_YAW */
    int16_t yaw_speed;       /* cam_obj+0 (default 0x0200) */
    int16_t dist;            /* cam_obj+2 (default 0x0100, 2P 0x0180) */
    int16_t lead_yaw;        /* cam_obj+12 (from func_06030CA4) */
    int16_t yaw_offset;      /* cam_obj+20 (from D_06030034[stage]) */
    int16_t pitch_offset;    /* cam_obj+28 */
    int32_t y_offset;        /* cam_obj+8 */
    int32_t smoothed_y;      /* cam_obj+44 */
    int32_t lead_vx;         /* D_0602FF30 */
    int32_t track_y;         /* D_0602FF34 */
    int32_t pitch_dist;      /* D_0602FF38 (default 0x01800000) */
    int16_t sin_yaw, cos_yaw;     /* GBR_CAM_SIN/COS_YAW (2.14) */
    int16_t sin_pitch, cos_pitch; /* GBR_CAM_SIN/COS_PITCH (2.14) */
    int16_t focal;           /* GBR_CAM_FOCAL (0x0100) */
    uint8_t stage;           /* GBR_STAGE */
    uint8_t y_smooth_flag;   /* cam_obj+5 (D_06030054[stage]) */
    uint8_t aspect_mode;     /* D_060CB001 (0=4:3, 1=16:9, 2=1:1) */
    uint16_t flags;          /* GBR_CAM_FLAGS (+210) */
};

/* Mirrors func_0602FF50: initialize camera state for a stage. */
void cam_init(struct cam_state *cs, uint8_t stage, uint8_t two_player);

/* Evaluate the piecewise-linear camera height envelope (func_06031BA4 /
 * .L06031D98) from a big-endian height segment stream {s16 y0, s16 len, s16 y1, ...}. */
int32_t cam_eval_height_curve(const uint8_t *curve_be, int32_t course_pos);

/* Mirrors func_06030344 (normal-stage chase camera update):
 * updates cs from player object `target` and optional `height_y` (from
 * cam_eval_height_curve or target->b.y), builds the view matrix on `ms`,
 * and fills `tcam` if non-NULL. */
void cam_update_normal(struct cam_state *cs,
                       const struct obj_node *target,
                       int32_t target_height_y,
                       struct mtx_stack *ms,
                       struct terrain_cam *tcam);

/* Copy camera state into struct terrain_cam for terrain_render(). */
void cam_fill_terrain_cam(const struct cam_state *cs, struct terrain_cam *tcam);

#endif
