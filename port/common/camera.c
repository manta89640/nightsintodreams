/* asm/game/0602FF50.s, 06030098.s, 06031298.s */
#include "camera.h"

#include <string.h>

#include "atan_lut.h"

static inline int16_t rd_be16s(const uint8_t *p)
{
    return (int16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

int16_t math_atan2(int32_t x, int32_t y)
{
    /* Fold into the first octant, look up atan(y / x), then unfold. */
    uint32_t oct = 0;
    if (x < 0) {
        x = -x;
        oct = 1u;
    }
    if (y < 0) {
        y = -y;
        oct |= 2u;
    }
    if (x < y) {
        int32_t tmp = x;
        x = y;
        y = tmp;
        oct |= 4u;
    }

    int32_t q = sh2_divu64((int16_t)((uint32_t)y >> 16), (uint32_t)y << 16, x);
    uint32_t idx = ((uint32_t)q >> 4) & 0xFFFFu;
    if (idx > 4096u) {
        idx = 4096u;
    }
    uint16_t t = atan_table[idx];

    switch (oct) {
    case 0: return (int16_t)t;
    case 1: return (int16_t)(0x8000u - t);
    case 2: return (int16_t)(0x0000u - t);
    case 3: return (int16_t)(0x8000u + t);
    case 4: return (int16_t)(0x4000u - t);
    case 5: return (int16_t)(0x4000u + t);
    case 6: return (int16_t)(0xC000u + t);
    case 7: return (int16_t)(0xC000u - t);
    default: return 0;
    }
}

int math_angle_step_toward(int16_t *cur, int16_t target, int16_t step)
{
    int16_t diff = (int16_t)((uint16_t)target - (uint16_t)*cur);
    if (diff > 0) {
        if (step >= diff) {
            *cur = (int16_t)((uint16_t)*cur + (uint16_t)diff);
            return 1;
        }
        *cur = (int16_t)((uint16_t)*cur + (uint16_t)step);
        return 0;
    } else {
        int16_t nstep = (int16_t)(-step);
        if (diff <= nstep) {
            *cur = (int16_t)((uint16_t)*cur + (uint16_t)nstep);
            return 0;
        }
        *cur = (int16_t)((uint16_t)*cur + (uint16_t)diff);
        return -1;
    }
}

int math_step_toward(int32_t *cur, int32_t target, int32_t step)
{
    if (*cur > target) {
        *cur -= step;
        if (*cur <= target) {
            *cur = target;
            return -1;
        }
        return 0;
    } else {
        *cur += step;
        if (*cur >= target) {
            *cur = target;
            return 1;
        }
        return 0;
    }
}

/* D_06030034 */
static const int16_t stage_yaw_offset[16] = {
    0, 0, 0, 0, 0x4000, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
};

/* D_06030054 */
static const uint8_t stage_y_smooth[16] = {
    1, 0, 1, 1, 1, 1, 1, 0, 1, 1, 1, 1, 1, 0, 1, 0
};

/* D_0603008C: camera distance scale (16.16) per aspect_mode. */
static const int32_t aspect_dist_scale[3] = {
    0x00010000, 0x00013000, 0x00011800
};

void cam_init(struct cam_state *cs, uint8_t stage, uint8_t two_player)
{
    memset(cs, 0, sizeof(*cs));
    cs->stage = stage;
    cs->yaw_speed = 0x0200;
    cs->dist = two_player ? 0x0180 : 0x0100;
    cs->pitch_dist = 0x01800000;
    cs->yaw_offset = (stage < 16u) ? stage_yaw_offset[stage] : 0;
    cs->y_smooth_flag = (stage < 16u) ? stage_y_smooth[stage] : 0u;
    cs->focal = 0x0100;
    int32_t s, c;
    sh2_sincos_14(0, &s, &c);
    cs->sin_yaw = (int16_t)s;
    cs->cos_yaw = (int16_t)c;
    cs->sin_pitch = (int16_t)s;
    cs->cos_pitch = (int16_t)c;
}

int32_t cam_eval_height_curve(const uint8_t *curve_be, int32_t course_pos)
{
    int32_t y0 = (int32_t)rd_be16s(curve_be);
    curve_be += 2;
    int32_t accum = 0;

    for (;;) {
        int32_t slen_i = (int32_t)rd_be16s(curve_be);
        curve_be += 2;
        if (slen_i < 0) {
            return y0 << 16;
        }
        int32_t slen = slen_i << 16;
        accum += slen;
        if (accum > course_pos) {
            int32_t y1 = (int32_t)rd_be16s(curve_be);
            int32_t y0_fx = y0 << 16;
            int32_t dy = (y1 << 16) - y0_fx;
            int32_t local = course_pos - (accum - slen);
            int32_t frac = sh2_divu64((int16_t)((uint32_t)local >> 16),
                                      (uint32_t)local << 16, slen);
            return y0_fx + sh2_fxmul(frac, dy);
        }
        y0 = (int32_t)rd_be16s(curve_be);
        curve_be += 2;
    }
}

void cam_fill_terrain_cam(const struct cam_state *cs, struct terrain_cam *tcam)
{
    tcam->x = cs->x;
    tcam->y = cs->y;
    tcam->z = cs->z;
    tcam->sin_yaw = (int32_t)cs->sin_yaw << 16;
    tcam->cos_yaw = (int32_t)cs->cos_yaw << 16;
    tcam->sin_pitch = (int32_t)cs->sin_pitch << 16;
    tcam->cos_pitch = (int32_t)cs->cos_pitch << 16;
    tcam->focal_copy = cs->focal;
    tcam->focal = cs->focal;
    tcam->pitch = cs->pitch;
    tcam->yaw = cs->yaw;
}

void cam_update_chase(struct cam_state *cs,
                      const struct obj_node *target,
                      int32_t target_height_y,
                      struct mtx_stack *ms,
                      struct terrain_cam *tcam)
{
    /* Lead the yaw by the target's speed along the course, eased in at
     * 0x1000 per tick (func_06030CA4). */
    if ((cs->flags & 1u) == 0u) {
        int32_t vx = target->b.vx;
        if (cs->lead_vx > vx) {
            cs->lead_vx -= 0x1000;
            if (cs->lead_vx < vx) {
                cs->lead_vx = vx;
            }
        } else if (cs->lead_vx < vx) {
            cs->lead_vx += 0x1000;
            if (cs->lead_vx > vx) {
                cs->lead_vx = vx;
            }
        }
        int32_t lead = cs->lead_vx >> 7;
        if (lead >= 0x1800) {
            lead = 0x1800;
        }
        if (lead <= -0x1800) {
            lead = -0x1800;
        }
        cs->lead_yaw = (int16_t)lead;
    }

    /* The game aims at the target offset by (-0x1800, lead_vx): leftovers in
     * r5 and r6 from func_06030CA4 get added in. GBR_CAM_FOCUS still holds the
     * target position itself. */
    cs->focus_x = target->b.x;
    cs->focus_y = target->b.y;
    cs->focus_z = target->b.z;
    int32_t aim_x = target->b.x - 0x1800;
    int32_t aim_y = target->b.y + cs->lead_vx;
    int32_t aim_z = target->b.z;

    /* Follow the height at up to 8 units per tick, never more than 256
     * behind. */
    int32_t ty = target_height_y;
    if (cs->y_smooth_flag != 0u) {
        int32_t step_y = 8 << 16;
        int32_t track = cs->track_y;
        if (track > ty) {
            track -= step_y;
            if (track < ty) {
                track = ty;
            }
        } else if (track < ty) {
            track += step_y;
            if (track > ty) {
                track = ty;
            }
        }
        int32_t diff = ty - track;
        if (diff < 0) {
            diff = -diff;
        }
        if (diff >= 0x01000000) {
            track = (ty >= track) ? (ty - 0x01000000) : (ty + 0x01000000);
        }
        ty = track;
    }
    cs->track_y = ty;

    /* smoothed_y stays within 16 units of the aim point. */
    int32_t dy = aim_y - cs->smoothed_y;
    if (dy >= (16 << 16)) {
        cs->smoothed_y = aim_y - (16 << 16);
    } else if (dy <= -(16 << 16)) {
        cs->smoothed_y = aim_y + (16 << 16);
    }

    /* Pitch toward track_y, within +-45 degrees. */
    int16_t pitch_ang = math_atan2(cs->pitch_dist, cs->smoothed_y - cs->track_y);
    if (pitch_ang >= 0x2000) {
        pitch_ang = 0x2000;
    }
    if (pitch_ang < -0x2000) {
        pitch_ang = -0x2000;
    }
    int16_t desired_pitch = (int16_t)((uint16_t)cs->pitch_offset + (uint16_t)pitch_ang);
    math_angle_step_toward(&cs->pitch, desired_pitch, 0x0200);

    int32_t sp, cp;
    sh2_sincos_14(cs->pitch, &sp, &cp);
    cs->sin_pitch = (int16_t)sp;
    cs->cos_pitch = (int16_t)cp;

    uint32_t aspect = (cs->aspect_mode < 3u) ? cs->aspect_mode : 0u;
    int32_t dist_scaled = sh2_fxmul(aspect_dist_scale[aspect], (int32_t)cs->dist << 8);
    int32_t py_ofs = sh2_fxmul(dist_scaled, sp << 10);
    int32_t pz_ofs = cp << 10;
    cs->y = cs->smoothed_y - py_ofs + cs->y_offset;
    int32_t back_z = aim_z - pz_ofs;

    /* Turn toward the target's heading, at most yaw_speed per tick. */
    int16_t desired_yaw = (int16_t)((uint16_t)target->b.rot_y +
                                    (uint16_t)cs->yaw_offset +
                                    (uint16_t)cs->lead_yaw);
    int16_t ydiff = (int16_t)((uint16_t)desired_yaw - (uint16_t)cs->yaw);
    if (ydiff > 0) {
        if (ydiff > cs->yaw_speed) {
            ydiff = cs->yaw_speed;
        }
    } else if (ydiff < 0) {
        if (ydiff < (int16_t)(-cs->yaw_speed)) {
            ydiff = (int16_t)(-cs->yaw_speed);
        }
    }
    cs->yaw = (int16_t)((uint16_t)cs->yaw + (uint16_t)ydiff);

    int32_t sin_y, cos_y;
    sh2_sincos_14(cs->yaw, &sin_y, &cos_y);
    cs->sin_yaw = (int16_t)sin_y;
    cs->cos_yaw = (int16_t)cos_y;

    /* Swing the back-offset round by yaw. */
    int16_t dz_int = (int16_t)((uint32_t)(back_z - aim_z) >> 16);
    int32_t rx = (-((int32_t)(int16_t)sin_y * (int32_t)dz_int)) << 2;
    int32_t rz = (((int32_t)(int16_t)cos_y * (int32_t)dz_int)) << 2;
    rx = sh2_fxmul(dist_scaled, rx);
    rz = sh2_fxmul(dist_scaled, rz);
    cs->x = aim_x - rx;
    cs->z = aim_z + rz;

    if (ms) {
        mtx_pop(ms);
        mtx_push_identity(ms);
        mtx_rot_x(ms, cs->pitch);
        mtx_rot_y(ms, (int16_t)(-cs->yaw));
        mtx_translate(ms, -cs->x, -cs->y, -cs->z);
    }

    if (tcam) {
        cam_fill_terrain_cam(cs, tcam);
    }
}
