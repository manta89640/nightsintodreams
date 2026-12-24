/* asm/game/0602FF50.s, 06030098.s, 06031298.s */
#include "boss.h"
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
    if (!x && !y) {
        return 0x3FFF;      /* the game looks this up just before its table */
    }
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

    int32_t q = math_div64((int16_t)((uint32_t)y >> 16), (uint32_t)y << 16, x);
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
    math_sincos(0, &s, &c);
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
            return y0;
        }
        int32_t slen = slen_i << 16;
        accum += slen;
        if (accum > course_pos) {
            int32_t y1 = (int32_t)rd_be16s(curve_be);
            int32_t y0_fx = y0 << 16;
            int32_t dy = (y1 << 16) - y0_fx;
            int32_t local = course_pos - (accum - slen);
            int32_t frac = math_div64((int16_t)((uint32_t)local >> 16),
                                      (uint32_t)local << 16, slen);
            return y0_fx + math_fxmul(frac, dy);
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
    math_sincos(cs->pitch, &sp, &cp);
    cs->sin_pitch = (int16_t)sp;
    cs->cos_pitch = (int16_t)cp;

    uint32_t aspect = (cs->aspect_mode < 3u) ? cs->aspect_mode : 0u;
    int32_t dist_scaled = math_fxmul(aspect_dist_scale[aspect], (int32_t)cs->dist << 8);
    int32_t py_ofs = math_fxmul(dist_scaled, sp << 10);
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
    math_sincos(cs->yaw, &sin_y, &cos_y);
    cs->sin_yaw = (int16_t)sin_y;
    cs->cos_yaw = (int16_t)cos_y;

    /* Swing the back-offset round by yaw. */
    int16_t dz_int = (int16_t)((uint32_t)(back_z - aim_z) >> 16);
    int32_t rx = (-((int32_t)(int16_t)sin_y * (int32_t)dz_int)) << 2;
    int32_t rz = (((int32_t)(int16_t)cos_y * (int32_t)dz_int)) << 2;
    rx = math_fxmul(dist_scaled, rx);
    rz = math_fxmul(dist_scaled, rz);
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

uint32_t math_sqrt(uint32_t v)
{
    /* Two bits a step: 16 steps, or fewer on a pre-shifted small value. */
    int steps;
    uint32_t rest;
    if ((int32_t)v >= 0x10000) {
        steps = 16;
        rest = v;
    } else if ((int32_t)v >= 0x400) {
        steps = 8;
        rest = v << 16;
    } else {
        steps = 5;
        rest = ((v << 8) >> 2) << 16;
    }
    uint32_t root = 0, rem = 0;
    while (steps-- > 0) {
        rem = (rem << 2) | (rest >> 30);
        rest <<= 2;
        root = root * 2 + 1;
        if (root > rem) {
            root -= 1;
        } else {
            rem -= root;
            root += 1;
        }
    }
    return root >> 1;
}

/* math_dist2d (0x06007D30) */
uint32_t math_dist2d(int16_t x0, int16_t z0, int16_t x1, int16_t z1)
{
    int16_t dx = (int16_t)((uint16_t)x1 - (uint16_t)x0);
    int16_t dz = (int16_t)((uint16_t)z1 - (uint16_t)z0);
    return math_sqrt((uint32_t)((int32_t)dx * (int32_t)dx + (int32_t)dz * (int32_t)dz));
}

static inline int32_t shl32(int32_t v, unsigned n)
{
    return (int32_t)((uint32_t)v << n);
}

/* The player's form, obj+6: nonzero for the children. */
static uint8_t target_form(const struct obj_node *t)
{
    return t->b.work0[6];
}

/* Turns yaw toward want by at most speed, the shortest way round. */
static int16_t turn_yaw(int16_t yaw, int16_t want, int16_t speed)
{
    int16_t d = (int16_t)((uint16_t)want - (uint16_t)yaw);
    if (d == 0) {
        return yaw;
    }
    int32_t step;
    if (d > 0) {
        step = (speed >= d) ? d : speed;
    } else {
        step = -speed;
        if (!(step >= d)) {
            step = d;
        }
    }
    return (int16_t)((uint16_t)yaw + (uint16_t)step);
}

static int32_t scaled_dist(const struct cam_state *cs)
{
    return math_fxmul(aspect_dist_scale[cs->aspect_mode < 3u ? cs->aspect_mode : 0u],
                      shl32(cs->dist, 8));
}

/* func_06030950: a probe offset (dx, dz) turned by the yaw and scaled by the
 * distance. */
static void turn_probe(const struct cam_state *cs, int32_t s, int32_t c,
                       int16_t dx, int16_t dz, int32_t *ox, int32_t *oz)
{
    int32_t x = (int32_t)(int16_t)c * dx - (int32_t)(int16_t)s * dz;
    int32_t z = (int32_t)(int16_t)c * dz + (int32_t)(int16_t)s * dx;
    int32_t d = scaled_dist(cs);
    *ox = math_fxmul(d, shl32(x, 2));
    *oz = math_fxmul(d, shl32(z, 2));
}

/* func_06030894: while following a child, the lowest floor among points
 * where the camera might end up, those below the aim point counting for only
 * part of their depth. */
static int32_t child_floor(const struct cam_state *cs, const struct cam_world *w)
{
    /* D_06030930: probe x, z, and the depth scale (8.8) below the aim. */
    static const int16_t probes[5][3] = {
        { 0, -256, 0x0200 }, { 0, -128, 0x0400 }, { 0x58, -128, 0x0400 },
        { -0x58, -128, 0x0400 }, { 0, -64, 0x0800 },
    };
    int16_t yaw = turn_yaw(cs->yaw, (int16_t)(cs->lead_yaw + cs->yaw_offset + cs->focus_yaw),
                           cs->yaw_speed);
    int32_t s, c;
    math_sincos(yaw, &s, &c);
    int32_t lowest = 0x70000000;
    /* The list ends at the first negative x, so only the first three count. */
    for (int k = 0; k < 5 && probes[k][0] >= 0; k++) {
        int32_t ox, oz, ceil, floor;
        turn_probe(cs, s, c, probes[k][0], probes[k][1], &ox, &oz);
        ground_height(w->ground, cs->aim_x - ox, cs->aim_z + oz, cs->y, &ceil, &floor);
        int32_t d = floor - cs->aim_y;
        if (d < 0) {
            d = math_fxmul(shl32(probes[k][2], 8), d);
        }
        d += cs->aim_y;
        if (d < lowest) {
            lowest = d;
        }
    }
    return lowest;
}

/* func_06030CA4: leads the yaw by the target's speed along the course. The
 * game leaves offsets in r5 and r6 that func_06030344 adds to the aim. */
static void cam_lead(struct cam_state *cs, const struct obj_node *t,
                     int32_t *ox, int32_t *oy)
{
    if ((cs->stage & 1) || (cs->flags & 1u)) {
        return;
    }
    uint8_t form = target_form(t);
    if (form == 1 || form == 2) {
        math_angle_step_toward(&cs->lead_yaw, 0, 0x0200);
        cs->lead_yaw = 0;
        return;
    }
    math_step_toward(&cs->lead_vx, t->b.vx, 0x1000);
    int32_t lead = cs->lead_vx >> 7;
    if (lead >= 0x1800) {
        lead = 0x1800;
    }
    if (!(lead > -0x1800)) {
        lead = -0x1800;
    }
    cs->lead_yaw = (int16_t)lead;
    *ox = -0x1800;
    *oy = cs->lead_vx;
}

/* func_060310C4: camera mode 1, watching a target from fixed_x/y/z. */
static void cam_look_fixed(struct cam_state *cs, const struct obj_node *target,
                           const struct cam_world *w, struct mtx_stack *ms)
{
    int32_t tx, ty, tz;
    if (cs->ctrl_flags & 4u) {
        tx = w->look_x;
        ty = w->look_y;
        tz = w->look_z;
    } else {
        uint8_t form = target_form(target);
        if (form != 0 && !(cs->ctrl_flags & 8u)) {
            uint8_t hi = (uint8_t)(w->pad_trig >> 8);
            if (hi & 24u) {
                int16_t d = 0;
                if (hi & 16u) {
                    d = 0x4000;
                }
                if (hi & 8u) {
                    d = (int16_t)0xC000;
                }
                cs->yaw_offset = (int16_t)((uint16_t)(cs->yaw_offset + d) & 0xC000u);
            }
        }
        cs->focus_yaw = form ? 0 : target->b.rot_y;
        int16_t want = (int16_t)(cs->lead_yaw + cs->yaw_offset + cs->focus_yaw);
        cs->yaw = (cs->stage & 1u) ? want : turn_yaw(cs->yaw, want, cs->yaw_speed);
        tx = target->b.x;
        ty = target->b.y;
        tz = target->b.z;
    }

    cs->x = cs->fixed_x;
    cs->y = cs->fixed_y;
    cs->z = cs->fixed_z;

    cs->look_yaw = math_atan2(tz - cs->z, tx - cs->x);
    int32_t sy, cy;
    math_sincos(cs->look_yaw, &sy, &cy);
    cs->sin_yaw = (int16_t)sy;
    cs->cos_yaw = (int16_t)cy;

    uint32_t hd = math_dist2d((int16_t)((uint32_t)cs->x >> 16),
                              (int16_t)((uint32_t)cs->z >> 16),
                              (int16_t)((uint32_t)tx >> 16),
                              (int16_t)((uint32_t)tz >> 16));
    cs->pitch = math_atan2(shl32((int32_t)hd, 16), ty - cs->y);
    int32_t sp, cp;
    math_sincos(cs->pitch, &sp, &cp);
    cs->sin_pitch = (int16_t)sp;
    cs->cos_pitch = (int16_t)cp;

    cs->track_y = ty;
    cs->gbr_yaw = cs->look_yaw;

    if (ms) {
        mtx_pop(ms);
        mtx_push_identity(ms);
        mtx_rot_x(ms, cs->pitch);
        mtx_rot_y(ms, (int16_t)(-cs->look_yaw));
        mtx_translate(ms, -cs->x, -cs->y, -cs->z);
    }
}

int32_t cam_stage_height(struct cam_state *cs, const struct obj_node *target,
                         const struct cam_world *w)
{
    static const uint32_t curve_tbl[6] = {
        0x060312E4u, 0x060313F8u, 0x06031560u,
        0x060316D4u, 0x060318D0u, 0x06031A14u,
    };
    int32_t want_y = target->b.y;
    if (w->stage & 1u)
        return boss_cam_height(cs, target, w);
    if ( (w->stage >> 1) < 6u && w->nights &&
        !(w->stage == 4 && (cs->ctrl_flags & 1u) != 0u)) {
        if (!(w->stage == 10 && target->b.course == 13) &&
            (w->debug_flags & 2u) == 0u && cs->zoom_state == 0u) {
            cs->pitch_offset = 0;
            cs->yaw_offset = 0;
        }
        cs->zoom_req = 0;
        if (cs->yaw_speed < 0x0200) {
            cs->yaw_speed = 0x0200;
        }
        uint32_t tbl_addr = curve_tbl[w->stage >> 1];
        uint32_t entry_off = (tbl_addr - 0x06004000u) + (uint32_t)(uint8_t)target->b.course * 4u;
        if (entry_off + 4u <= w->nights_size) {
            uint32_t caddr = ((uint32_t)w->nights[entry_off] << 24) |
                             ((uint32_t)w->nights[entry_off + 1] << 16) |
                             ((uint32_t)w->nights[entry_off + 2] << 8) |
                             (uint32_t)w->nights[entry_off + 3];
            if (caddr >= 0x06004000u && caddr - 0x06004000u + 2u <= w->nights_size) {
                const uint8_t *cp = w->nights + (caddr - 0x06004000u);
                if (rd_be16s(cp) >= 0) {
                    want_y = cam_eval_height_curve(cp, target->b.course_pos);
                }
            }
        }
    }
    return want_y;
}

void cam_follow(struct cam_state *cs, const struct obj_node *target,
                const struct cam_world *w, struct mtx_stack *ms)
{
    uint8_t form = target_form(target);
    cs->y_smooth_flag = stage_y_smooth[cs->stage & 15u];
    if (!(cs->flags & 1u) && form != 0) {
        cs->lead_yaw = 0;
    }

    if (cs->mode == 1) {
        cam_look_fixed(cs, target, w, ms);
        return;
    }

    int32_t ox = 0, oy = 0;
    cam_lead(cs, target, &ox, &oy);
    if (cs->flags & 2u) {
        cs->aim_x = ox + cs->focus_x;
        cs->aim_y = oy + cs->focus_y;
        cs->aim_z = cs->focus_z;
    } else {
        cs->focus_x = target->b.x;
        cs->focus_y = target->b.y;
        cs->focus_z = target->b.z;
        cs->focus_yaw = form ? 0 : target->b.rot_y;
        cs->aim_x = ox + target->b.x;
        cs->aim_y = oy + target->b.y;
        cs->aim_z = target->b.z;
    }

    /* func_0603098C: with a child, L and R turn the view by 90 degrees. */
    uint8_t trig_hi = (uint8_t)(w->pad_trig >> 8);
    if (form != 0 && (trig_hi & 0x18u)) {
        int16_t turn = 0;
        if (trig_hi & 0x10u) {
            turn = 0x4000;
        }
        if (trig_hi & 0x08u) {
            turn = (int16_t)0xC000;
        }
        cs->yaw_offset = (int16_t)(((uint16_t)cs->yaw_offset + (uint16_t)turn) & 0xC000u);
    }

    int32_t want_y;
    int32_t step = 8;
    int smooth = 1;
    if (form == 1 || form == 2) {
        cs->zoom_req = 0;
        cs->pitch_offset = 0;
        int32_t low = child_floor(cs, w) + (int32_t)0xFFA00000;
        want_y = target->b.y + (int32_t)0xFFE00000;
        if (low >= want_y) {
            step = 4;
        } else {
            want_y = low;
        }
    } else {
        want_y = cam_stage_height(cs, target, w);
        smooth = cs->y_smooth_flag != 0;
    }

    int32_t track = want_y;
    if (smooth) {
        track = cs->track_y;
        int32_t st = shl32(step, 16);
        if (track > want_y) {
            track -= st;
            if (!(track >= want_y)) {
                track = want_y;
            }
        } else if (track < want_y) {
            track += st;
            if (track > want_y) {
                track = want_y;
            }
        }
        int32_t gap = want_y - track;
        if (gap < 0) {
            gap = -gap;
        }
        if (gap >= 0x01000000) {
            track = (want_y >= track) ? want_y - 0x01000000 : want_y + 0x01000000;
        }
    }
    cs->track_y = track;

    /* smoothed_y stays within 16 units of the aim point. */
    int32_t dy = cs->aim_y - cs->smoothed_y;
    if (dy >= (16 << 16)) {
        cs->smoothed_y = cs->aim_y - (16 << 16);
    } else if (!(dy > -(16 << 16))) {
        cs->smoothed_y = cs->aim_y + (16 << 16);
    }

    int32_t run = cs->pitch_dist;
    if (form != 0) {
        run = math_fxmul(aspect_dist_scale[cs->aspect_mode < 3u ? cs->aspect_mode : 0u],
                         shl32(cs->dist, 16));
    }
    int16_t pitch_ang = math_atan2(run, cs->smoothed_y - cs->track_y);
    if (form == 0) {
        if (pitch_ang >= 0x2000) {
            pitch_ang = 0x2000;
        }
        if (!(pitch_ang >= -0x2000)) {
            pitch_ang = -0x2000;
        }
    }
    math_angle_step_toward(&cs->pitch, (int16_t)(cs->pitch_offset + pitch_ang), 0x0200);
    int32_t sp, cp;
    math_sincos(cs->pitch, &sp, &cp);
    cs->sin_pitch = (int16_t)sp;
    cs->cos_pitch = (int16_t)cp;
    int32_t dist_scaled = scaled_dist(cs);
    cs->y = cs->y_offset + cs->smoothed_y - math_fxmul(dist_scaled, shl32(sp, 10));
    int32_t back_z = cs->aim_z - shl32(cp, 10);

    /* Even stages turn toward the target's heading. */
    int16_t want_yaw = w->stage & 1u ? boss_cam_yaw(cs, target, w) : (int16_t)(cs->lead_yaw + cs->yaw_offset + cs->focus_yaw);
    cs->yaw = w->stage & 1u && w->stage != 5 ? want_yaw : turn_yaw(cs->yaw, want_yaw, cs->yaw_speed);
    int32_t sy, cy;
    math_sincos(cs->yaw, &sy, &cy);
    cs->sin_yaw = (int16_t)sy;
    cs->cos_yaw = (int16_t)cy;

    /* Swing the back-offset round by yaw. */
    int32_t dz = (int16_t)((uint32_t)(back_z - cs->aim_z) >> 16);
    int32_t rx = shl32(-(int32_t)(int16_t)sy * dz, 2);
    int32_t rz = shl32((int32_t)(int16_t)cy * dz, 2);
    cs->x = cs->aim_x - math_fxmul(dist_scaled, rx);
    cs->z = cs->aim_z + math_fxmul(dist_scaled, rz);
    cs->gbr_yaw = cs->yaw;

    if (ms) {
        mtx_pop(ms);
        mtx_push_identity(ms);
        mtx_rot_x(ms, cs->pitch);
        mtx_rot_y(ms, (int16_t)(-cs->yaw));
        mtx_translate(ms, -cs->x, -cs->y, -cs->z);
    }
}

static void put16be(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put32be(uint8_t *p, uint32_t v)
{
    put16be(p, (uint16_t)(v >> 16));
    put16be(p + 2, (uint16_t)v);
}

void cam_pack(const struct cam_state *cs, uint8_t body[80], uint8_t gbr_cam[52])
{
    memset(body, 0, 80);
    put16be(body + 0, (uint16_t)cs->yaw_speed);
    put16be(body + 2, (uint16_t)cs->dist);
    body[4] = cs->mode;
    body[5] = cs->y_smooth_flag;
    body[6] = cs->zoom_req;
    body[7] = cs->zoom_state;
    put32be(body + 8, (uint32_t)cs->y_offset);
    put16be(body + 12, (uint16_t)cs->lead_yaw);
    put16be(body + 14, (uint16_t)cs->look_yaw);
    put16be(body + 20, (uint16_t)cs->yaw_offset);
    put16be(body + 22, (uint16_t)cs->pitch);
    put16be(body + 24, (uint16_t)cs->yaw);
    put16be(body + 28, (uint16_t)cs->pitch_offset);
    put32be(body + 32, (uint32_t)cs->aim_x);
    put32be(body + 36, (uint32_t)cs->aim_y);
    put32be(body + 40, (uint32_t)cs->aim_z);
    put32be(body + 44, (uint32_t)cs->smoothed_y);
    put32be(body + 48, (uint32_t)cs->x);
    put32be(body + 52, (uint32_t)cs->y);
    put32be(body + 56, (uint32_t)cs->z);

    memset(gbr_cam, 0, 52);
    put32be(gbr_cam + 0x00, (uint32_t)cs->x);
    put32be(gbr_cam + 0x04, (uint32_t)cs->y);
    put32be(gbr_cam + 0x08, (uint32_t)cs->z);
    put16be(gbr_cam + 0x0C, (uint16_t)cs->sin_yaw);
    put16be(gbr_cam + 0x10, (uint16_t)cs->cos_yaw);
    put16be(gbr_cam + 0x14, (uint16_t)cs->sin_pitch);
    put16be(gbr_cam + 0x18, (uint16_t)cs->cos_pitch);
    put16be(gbr_cam + 0x1C, (uint16_t)cs->focal);
    put16be(gbr_cam + 0x1E, (uint16_t)cs->focal);
    put16be(gbr_cam + 0x20, (uint16_t)cs->pitch);
    put16be(gbr_cam + 0x22, (uint16_t)cs->gbr_yaw);
    put32be(gbr_cam + 0x24, (uint32_t)cs->focus_x);
    put32be(gbr_cam + 0x28, (uint32_t)cs->focus_y);
    put32be(gbr_cam + 0x2C, (uint32_t)cs->focus_z);
    put16be(gbr_cam + 0x30, (uint16_t)cs->focus_yaw);
    put16be(gbr_cam + 0x32, cs->flags);
}
