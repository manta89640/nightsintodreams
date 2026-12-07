/* Exact integer C port of math_atan2 (0x06007C1C), math_angle_step_toward
 * (0x06031DFE), and the normal-stage chase camera (0602FF50.s, 06030098.s,
 * 06031298.s).
 */
#include "camera.h"

#include <string.h>

#include "atan_lut.h"

static inline int16_t rd_be16s(const uint8_t *p)
{
    return (int16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

int16_t sh2_atan2(int32_t x, int32_t y)
{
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
    uint16_t t = k_sh2_atan_lut[idx];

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

int sh2_angle_step_toward(int16_t *cur, int16_t target, int16_t step)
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

int sh2_step_toward_s32(int32_t *cur, int32_t target, int32_t step)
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

/* D_06030034: initial yaw offset per stage 0..15. */
static const int16_t k_stage_yaw_ofs[16] = {
    0, 0, 0, 0, 0x4000, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
};

/* D_06030054: camera Y smoothing flag per stage 0..15. */
static const uint8_t k_stage_y_smooth[16] = {
    1, 0, 1, 1, 1, 1, 1, 0, 1, 1, 1, 1, 1, 0, 1, 0
};

/* D_0603008C: aspect-mode camera distance multiplier (0=4:3, 1=16:9, 2=1:1). */
static const int32_t k_aspect_cam_dist[3] = {
    0x00010000, 0x00013000, 0x00011800
};

void cam_init(struct cam_state *cs, uint8_t stage, uint8_t two_player)
{
    memset(cs, 0, sizeof(*cs));
    cs->stage = stage;
    cs->yaw_speed = 0x0200;
    cs->dist = two_player ? 0x0180 : 0x0100;
    cs->pitch_dist = 0x01800000;
    cs->yaw_offset = (stage < 16u) ? k_stage_yaw_ofs[stage] : 0;
    cs->y_smooth_flag = (stage < 16u) ? k_stage_y_smooth[stage] : 0u;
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

/* Mirrors func_06030344 (normal-stage chase camera). */
void cam_update_normal(struct cam_state *cs,
                       const struct obj_node *target,
                       int32_t target_height_y,
                       struct mtx_stack *ms,
                       struct terrain_cam *tcam)
{
    /* 1. Lateral velocity lead (func_06030CA4, 06030CE8..06030D36). */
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

    /* 2. Focus point = target position (06030482..060304D0).
     * Note: in the original SH-2, func_06030CA4 clobbers r5 = -0x1800 and
     * r6 = lead_vx (D_0602FF30), which func_06030344 then adds into cam_obj+32
     * (focus_x) and cam_obj+36 (focus_y) while GBR_CAM_FOCUS_X/Y/Z hold the
     * un-offset target position. We mirror that exact behavior so cam_x/y/z
     * and the view matrix match SH-2 bit-for-bit. */
    cs->focus_x = target->b.x;
    cs->focus_y = target->b.y;
    cs->focus_z = target->b.z;
    int32_t cam_fx = target->b.x - 0x1800;
    int32_t cam_fy = target->b.y + cs->lead_vx;
    int32_t cam_fz = target->b.z;

    /* 3. Track Y smoothing (06030532..0603057A). */
    int32_t ty = target_height_y;
    if (cs->y_smooth_flag != 0u) {
        int32_t step_y = 8 << 16;
        int32_t cy = cs->track_y;
        if (cy > ty) {
            cy -= step_y;
            if (cy < ty) {
                cy = ty;
            }
        } else if (cy < ty) {
            cy += step_y;
            if (cy > ty) {
                cy = ty;
            }
        }
        int32_t diff = ty - cy;
        if (diff < 0) {
            diff = -diff;
        }
        if (diff >= 0x01000000) {
            cy = (ty >= cy) ? (ty - 0x01000000) : (ty + 0x01000000);
        }
        ty = cy;
    }
    cs->track_y = ty;

    /* 4. Vertical deadzone +-16 units around smoothed_y (0603057A..060305B0). */
    int32_t dy_focus = cam_fy - cs->smoothed_y;
    if (dy_focus >= (16 << 16)) {
        cs->smoothed_y = cam_fy - (16 << 16);
    } else if (dy_focus <= -(16 << 16)) {
        cs->smoothed_y = cam_fy + (16 << 16);
    }

    /* 5. Pitch from atan2(smoothed_y - track_y, pitch_dist), clamped +-0x2000 (060305B0..06030630). */
    int16_t p_ang = sh2_atan2(cs->pitch_dist, cs->smoothed_y - cs->track_y);
    if (p_ang >= 0x2000) {
        p_ang = 0x2000;
    }
    if (p_ang < -0x2000) {
        p_ang = -0x2000;
    }
    int16_t desired_pitch = (int16_t)((uint16_t)cs->pitch_offset + (uint16_t)p_ang);
    sh2_angle_step_toward(&cs->pitch, desired_pitch, 0x0200);

    int32_t sp, cp;
    sh2_sincos_14(cs->pitch, &sp, &cp);
    cs->sin_pitch = (int16_t)sp;
    cs->cos_pitch = (int16_t)cp;

    uint32_t am = (cs->aspect_mode < 3u) ? cs->aspect_mode : 0u;
    int32_t dist_scaled = sh2_fxmul(k_aspect_cam_dist[am], (int32_t)cs->dist << 8);
    int32_t py_ofs = sh2_fxmul(dist_scaled, sp << 10);
    int32_t pz_ofs = cp << 10;
    cs->y = cs->smoothed_y - py_ofs + cs->y_offset;
    int32_t cam_z_tmp = cam_fz - pz_ofs;

    /* 6. Yaw stepping toward target.rot_y + yaw_offset + lead_yaw (06030780..060307CC). */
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

    int32_t sy, cy_trig;
    sh2_sincos_14(cs->yaw, &sy, &cy_trig);
    cs->sin_yaw = (int16_t)sy;
    cs->cos_yaw = (int16_t)cy_trig;

    /* 7. Rotate horizontal back-offset by yaw (060307EC..06030840). */
    int16_t dz_int = (int16_t)((uint32_t)(cam_z_tmp - cam_fz) >> 16);
    int32_t rx = (-((int32_t)(int16_t)sy * (int32_t)dz_int)) << 2;
    int32_t rz = (((int32_t)(int16_t)cy_trig * (int32_t)dz_int)) << 2;
    rx = sh2_fxmul(dist_scaled, rx);
    rz = sh2_fxmul(dist_scaled, rz);
    cs->x = cam_fx - rx;
    cs->z = cam_fz + rz;

    /* 8. Build view matrix on mtx_stack (06030854..0603087A). */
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
