/* asm/game/06018D60.s (paths) and 06021E28.s (flight). */
#include "player.h"

#include <string.h>

#include "camera.h"
#include "mtx.h"

static inline uint16_t rd_be16u(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline int16_t rd_be16s(const uint8_t *p)
{
    return (int16_t)rd_be16u(p);
}

static inline uint32_t rd_be32u(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline int32_t rd_be32s(const uint8_t *p)
{
    return (int32_t)rd_be32u(p);
}

/* The game looks this up in D_06018CBE. */
static inline uint16_t branch_mask(int8_t bit_idx)
{
    return (uint16_t)(1u << (uint32_t)(bit_idx & 15));
}

uint32_t path_stage_course_addr(uint8_t stage)
{
    switch (stage) {
    case 0:  return 0x060B0F68u; /* Alps / PRG1P */
    case 2:  return 0x060B0C74u; /* Snow / PRG2P */
    case 4:  return 0x060B1CECu; /* Forest / PRG3P */
    case 6:  return 0x060B15E4u; /* Ocean / PRG4P */
    case 8:  return 0x060B0B80u; /* Rubber / PRG5P */
    case 10: return 0x060B0F58u; /* Magnet / PRG6P */
    default: return 0u;
    }
}

static const uint8_t *prg_ptr(const struct path_table *pt, uint32_t addr)
{
    if (!pt || !pt->prg_buf || addr < pt->prg_base) {
        return NULL;
    }
    uint32_t off = addr - pt->prg_base;
    if (off >= pt->prg_size) {
        return NULL;
    }
    return pt->prg_buf + off;
}

/* Shared body of path_eval and path_place_obj; `placing` selects the few
 * places where they differ. */
static void eval_path(const struct path_table *pt,
                      int8_t course, int32_t course_pos,
                      int placing, int16_t cur_yaw,
                      struct path_sample *out)
{
    const uint8_t *list_base = prg_ptr(pt, pt->course_list_addr);
    if (!list_base) {
        memset(out, 0, sizeof(*out));
        return;
    }

    int8_t c = course;
    int32_t pos = course_pos;
    const uint8_t *desc = list_base + (uint32_t)(uint8_t)c * 16u;
    int32_t clen = rd_be32s(desc + 4);

    /* Course descriptor, 16 bytes: segment list address, length, then for the
     * start and then the end: a branch_flags bit, the linked course, and the
     * linked course when that bit is set. */
    int guard;
    for (guard = 0; guard < 32; guard++) {
        if (pos < 0) {
            int8_t bit = (int8_t)desc[8];
            int8_t nxt;
            if (bit >= 0 && (pt->branch_flags & branch_mask(bit)) != 0u) {
                nxt = (int8_t)desc[10];
            } else {
                nxt = (int8_t)desc[9];
                if (nxt < 0) {
                    pos = 0;
                    break;
                }
            }
            c = nxt;
            desc = list_base + (uint32_t)(uint8_t)c * 16u;
            clen = rd_be32s(desc + 4);
            pos += clen;
        } else if (pos >= clen) {
            pos -= clen;
            int8_t bit = (int8_t)desc[11];
            int8_t nxt;
            if (bit >= 0 && (pt->branch_flags & branch_mask(bit)) != 0u) {
                nxt = (int8_t)desc[13];
            } else {
                nxt = (int8_t)desc[12];
                if (nxt < 0) {
                    pos = placing ? (clen - 0x00010000) : clen;
                    break;
                }
            }
            c = nxt;
            desc = list_base + (uint32_t)(uint8_t)c * 16u;
            clen = rd_be32s(desc + 4);
        } else {
            break;
        }
    }

    out->course = c;
    out->course_pos = pos;

    uint32_t seg_addr = rd_be32u(desc + 0);
    const uint8_t *seg = prg_ptr(pt, seg_addr);
    if (!seg) {
        out->x = 0;
        out->z = 0;
        out->yaw = cur_yaw;
        return;
    }

    int32_t x0 = (int32_t)rd_be16s(seg + 0);
    int32_t z0 = (int32_t)rd_be16s(seg + 2);
    seg += 4;
    int32_t accum = 0;

    for (;;) {
        int32_t slen_i = (int32_t)rd_be16s(seg + 0);
        seg += 2;
        if (slen_i < 0) {
            if (placing) {
                out->course_pos = accum;
                out->x = x0;
                out->z = z0;
                out->yaw = cur_yaw;
            } else {
                out->x = 0;
                out->z = 0;
                out->yaw = 0;
            }
            return;
        }
        int32_t slen = slen_i << 16;
        accum += slen;
        if (accum > pos) {
            int32_t x1 = (int32_t)rd_be16s(seg + 0);
            int32_t z1 = (int32_t)rd_be16s(seg + 2);
            seg += 4;
            x0 <<= 16;
            z0 <<= 16;
            x1 <<= 16;
            z1 <<= 16;

            int16_t kind = rd_be16s(seg + 8);
            int32_t local_pos = pos - (accum - slen);
            int32_t frac = math_div64((int16_t)((uint32_t)local_pos >> 16),
                                      (uint32_t)local_pos << 16, slen);

            if (kind >= 0) {
                /* Straight */
                int16_t seg_yaw = rd_be16s(seg + 0);
                int16_t yaw = seg_yaw;
                if (placing && kind != 0) {
                    int16_t diff = (int16_t)((uint16_t)seg_yaw - (uint16_t)cur_yaw);
                    if (diff > 0) {
                        if (diff > 0x0280) {
                            diff = 0x0280;
                        }
                    } else if (diff < 0) {
                        if (diff < -0x0280) {
                            diff = -0x0280;
                        }
                    }
                    yaw = (int16_t)((uint16_t)cur_yaw + (uint16_t)diff);
                }
                out->x = x0 + math_fxmul(frac, x1 - x0);
                out->z = z0 + math_fxmul(frac, z1 - z0);
                out->yaw = yaw;
                return;
            } else {
                /* Arc */
                int32_t ang_start = rd_be32s(seg + 10);
                int32_t ang_span = rd_be32s(seg + 14);
                int32_t ang = ang_start + math_fxmul(frac, ang_span);
                int16_t yaw = (int16_t)ang;
                if (ang_span < 0) {
                    yaw = (int16_t)((uint16_t)yaw + 0x8000u);
                }
                int32_t s, cs;
                math_sincos_fx((int16_t)ang, &s, &cs);
                int32_t radius = (int32_t)rd_be16s(seg + 0) << 16;
                int32_t ox = (int32_t)rd_be16s(seg + 2) << 16;
                int32_t oz = (int32_t)rd_be16s(seg + 4) << 16;
                out->x = x0 + ox + math_fxmul(radius, s);
                out->z = z0 + oz + math_fxmul(radius, cs);
                out->yaw = yaw;
                return;
            }
        }
        x0 = (int32_t)rd_be16s(seg + 0);
        z0 = (int32_t)rd_be16s(seg + 2);
        seg += 22;
    }
}

void path_eval(const struct path_table *pt, int8_t course, int32_t course_pos,
               struct path_sample *out)
{
    eval_path(pt, course, course_pos, 0, 0, out);
}

void path_place_obj(const struct path_table *pt, struct obj_node *obj)
{
    struct path_sample s;
    eval_path(pt, obj->b.course, obj->b.course_pos, 1, obj->b.rot_y, &s);
    obj->b.course = s.course;
    obj->b.course_pos = s.course_pos;
    obj->b.x = s.x;
    obj->b.z = s.z;
    obj->b.rot_y = s.yaw;
}

/* func_06024612 */
void player_step_velocity(struct player_flight_state *pf, struct obj_node *obj)
{
    int16_t ang = (int16_t)(((uint16_t)obj->b.work0[4] << 8) | (uint16_t)obj->b.work0[5]);
    pf->pitch_ang = ang;

    if (pf->boost_timer != 0u) {
        pf->boost_timer--;
        if (pf->thrust < 0x00060000) {
            pf->thrust += 0x02D8;
        }
    } else if ((pf->input_flags & 15u) == 0u) {
        pf->thrust -= 0x2000;
        if (pf->thrust < 0) {
            pf->thrust = 0;
        }
    }

    int32_t s, c;
    math_sincos(pf->pitch_ang, &s, &c);
    int32_t neg_c = -c;
    int32_t grav = (int16_t)((uint32_t)((int32_t)(int16_t)neg_c * 0x1000) >> 16);
    if (pf->thrust != 0) {
        pf->thrust += grav;
        if (pf->thrust < 0) {
            pf->thrust = 0;
        }
    }

    math_sincos_fx(pf->pitch_ang, &s, &c);
    int32_t vx = math_fxmul(pf->thrust, -s);
    int32_t vy = math_fxmul(pf->thrust, -c);

    int16_t abs_ang = (pf->pitch_ang < 0) ? (int16_t)(-pf->pitch_ang) : pf->pitch_ang;
    math_sincos((int16_t)(abs_ang << 1), &s, &c);
    int32_t drag = math_fxmul((int32_t)0xFFFFF800u, s);
    pf->inertia += drag;
    if (pf->inertia < 0) {
        pf->inertia = 0;
    }

    math_sincos_fx(pf->inertia_ang, &s, &c);
    vx += math_fxmul(pf->inertia, -s);
    vy += math_fxmul(pf->inertia, -c);
    vy += pf->grav_y;

    vx += pf->push_vx;
    vy += pf->push_vy;
    pf->push_vx = 0;
    pf->push_vy = 0;

    obj->b.vx = vx;
    obj->b.vy = vy;

    /* Drift speed eases toward thrust, less a quadratic drag. */
    int32_t inertia = pf->inertia;
    int32_t step = (int32_t)(int16_t)((uint32_t)pf->thrust >> 8) * 2;
    if (pf->thrust < 0) {
        if (inertia >= pf->thrust) {
            inertia -= step;
        }
    } else {
        if (inertia < pf->thrust) {
            inertia += step;
        }
    }
    int32_t damp = math_fxmul(inertia, inertia) >> 9;
    if (inertia >= 0) {
        inertia -= damp;
        inertia -= 0x0100;
        if (inertia < 0) {
            inertia = 0;
        }
    } else {
        inertia += damp;
        inertia += 0x0100;
        if (inertia >= 0) {
            inertia = 0;
        }
    }
    pf->inertia = inertia;

    /* Drift direction turns toward the flight direction, faster when slow and
     * fastest when more than 0x5000 off. */
    int32_t rem = 0x00050000 - pf->thrust;
    if (rem < 0) {
        rem = 0;
    }
    int32_t turn = 0x0280 + (int32_t)((uint32_t)rem >> 8);
    uint32_t target_u = (uint16_t)pf->pitch_ang;
    if (pf->thrust != 0) {
        uint32_t cur_u = (uint16_t)pf->inertia_ang;
        if (cur_u != target_u) {
            uint32_t diff = (target_u - cur_u) & 0xFFFFu;
            uint32_t wrapped = (diff + 0x5000u) & 0xFFFFu;
            if (wrapped >= 0xA000u) {
                turn = 0x0800;
            }
            if (diff >= 0x8000u) {
                turn = -turn;
            }
            int32_t before = (int32_t)cur_u - (int32_t)target_u;
            int32_t next_a = (int32_t)cur_u + turn;
            int32_t after = next_a - (int32_t)target_u;
            int32_t cross = (before >= 0 ? 1 : 0) + (after >= 0 ? 1 : 0);
            if (cross == 1) {
                cur_u = target_u;
            } else {
                cur_u = (uint32_t)next_a & 0xFFFFu;
            }
        }
        pf->inertia_ang = (int16_t)(cur_u & 0xFFFFu);
    }

    /* Total speed, big-endian in the first body word. */
    uint32_t speed = (uint32_t)(pf->thrust + pf->inertia);
    obj->b.work0[0] = (uint8_t)(speed >> 24);
    obj->b.work0[1] = (uint8_t)(speed >> 16);
    obj->b.work0[2] = (uint8_t)(speed >> 8);
    obj->b.work0[3] = (uint8_t)(speed);

    if (pf->thrust >= 0x00027000) {
        pf->grav_y = 0;
    } else {
        int32_t gy = pf->grav_y + 0x0200;
        if (gy >= 0x00050000) {
            gy = 0x00050000;
        }
        pf->grav_y = gy;
    }
}

/* -------------------------------------------------------------------------
 * Terrain height query (func_0601030C / func_060104EC in asm/game/0601030C.s)
 * ------------------------------------------------------------------------- */

static int32_t sample_grd_grid(const uint8_t *grd, uint32_t grd_size,
                               uint32_t grid_addr, int32_t x, int32_t z,
                               int32_t fallback)
{
    if ((int32_t)grid_addr <= 0 || grid_addr < GRD_LWRAM_BASE) {
        return fallback;
    }
    uint32_t goff = grid_addr - GRD_LWRAM_BASE;
    if (goff + 4u > grd_size) {
        return fallback;
    }
    uint32_t w = rd_be16u(grd + goff);
    uint32_t h = rd_be16u(grd + goff + 2u);
    if ((uint32_t)x >= (w << 24) || (uint32_t)z >= (h << 24)) {
        return fallback;
    }
    uint32_t gx = (uint32_t)x >> 24;
    uint32_t gz = (uint32_t)z >> 24;
    uint32_t ptr_off = goff + 4u + (gz * w + gx) * 4u;
    if (ptr_off + 4u > grd_size) {
        return fallback;
    }
    uint32_t patch_addr = rd_be32u(grd + ptr_off);
    if ((int32_t)patch_addr <= 0 || patch_addr < GRD_LWRAM_BASE) {
        return fallback;
    }
    uint32_t poff = patch_addr - GRD_LWRAM_BASE;

    /* Each patch has an 8-byte header followed by 9x9 u32 vertex heights. */
    uint32_t iz = ((uint32_t)z >> 16) & 0xE0u;
    uint32_t ix = (((uint32_t)x >> 16) & 0xE0u) >> 3;
    uint32_t voff = poff + 8u + iz + (iz >> 3) + ix;
    if (voff + 44u > grd_size) {
        return fallback;
    }
    uint32_t h00 = rd_be32u(grd + voff);
    uint32_t h10 = rd_be32u(grd + voff + 4u);
    uint32_t h01 = rd_be32u(grd + voff + 36u);
    uint32_t h11 = rd_be32u(grd + voff + 40u);
    if (h00 == 0xFFFFFFFFu || h10 == 0xFFFFFFFFu ||
        h01 == 0xFFFFFFFFu || h11 == 0xFFFFFFFFu) {
        return fallback;
    }

    int32_t step = 0x08000000; /* 1/32 in 0.32 */
    int32_t fz = (int32_t)(((uint32_t)z >> 16) & 31u);
    int32_t fx = (int32_t)(((uint32_t)x >> 16) & 31u);

    int32_t r6 = (int32_t)(h00 << 16);
    int32_t r8 = (int32_t)(h01 << 16);
    int32_t d0 = (int32_t)(((int64_t)step * (int64_t)(r8 - r6)) >> 32);
    r6 += d0 * fz;

    int32_t r7 = (int32_t)(h10 << 16);
    int32_t r9 = (int32_t)(h11 << 16);
    int32_t d1 = (int32_t)(((int64_t)step * (int64_t)(r9 - r7)) >> 32);
    r7 += d1 * fz;

    int32_t d2 = (int32_t)(((int64_t)step * (int64_t)(r7 - r6)) >> 32);
    uint32_t res = (uint32_t)(r6 + d2 * fx);
    return (int32_t)(res >> 2);
}

void player_terrain_height(const uint8_t *grd_buf, uint32_t grd_size,
                           int32_t x, int32_t z,
                           int32_t *out_floor, int32_t *out_ceil)
{
    if (!grd_buf || grd_size < 8u) {
        /* Stub func_060450F0 used before landscape_init. */
        *out_floor = 1;
        *out_ceil = 0x1E000000;
        return;
    }
    uint32_t ceil_grid = rd_be32u(grd_buf + 0u);
    uint32_t floor_grid = rd_be32u(grd_buf + 4u);
    *out_floor = sample_grd_grid(grd_buf, grd_size, floor_grid, x, z, 0);
    *out_ceil = sample_grd_grid(grd_buf, grd_size, ceil_grid, x, z, 0x3FFFFFFF);
}

/* -------------------------------------------------------------------------
 * Per-frame normal-flight update (func_060225E0 -> func_06022774)
 * ------------------------------------------------------------------------- */

/* D_06023C64: target flight angle for 4-bit d-pad bitmask (1=U,2=D,4=L,8=R). */
static const uint16_t k_dpad_target_ang[16] = {
    0x0000u, 0x0000u, 0x8000u, 0x0000u, 0x4000u, 0x2000u, 0x6000u, 0x4000u,
    0xC000u, 0xE000u, 0xA000u, 0xC000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u,
};

/* D_06023C84: 8-way octant index for 4-bit d-pad bitmask. */
static const uint8_t k_dpad_octant[16] = {
    0, 0, 4, 0, 2, 1, 3, 0, 6, 7, 5, 0, 0, 0, 0, 0,
};

/* D_06023C94: turn speed by octant difference (0..7). */
static const int16_t k_octant_turn_speed[8] = {
    0x0100, 0x0200, 0x0400, 0x0600, 0x0800, 0x0600, 0x0400, 0x0200,
};

/* D_06024AB2: flight pose motions by trigger_bits (0..3) and 16 roll sectors. */
static const int16_t k_flight_pose_tbl[4][16] = {
    { 0x1B, 0x1A, 0x18, 0x19, 0x19, 0x1E, 0x1C, 0x1B,
      0x1B, 0x1A, 0x1D, 0x18, 0x19, 0x19, 0x17, 0x1B },
    { 0xD4, 0xDA, 0xDA, 0xE0, 0xE0, 0xDD, 0xDD, 0xD7,
      0xD7, 0xD1, 0xCB, 0xC5, 0xC5, 0xC8, 0xCE, 0xD4 },
    { 0xD5, 0xDB, 0xDB, 0xE2, 0xE2, 0xDE, 0xDE, 0xD8,
      0xD8, 0xD2, 0xCC, 0xC6, 0xC6, 0xC9, 0xCF, 0xD5 },
    { 0xD6, 0xDC, 0xDC, 0xE1, 0xE1, 0xDF, 0xDF, 0xD9,
      0xD9, 0xD3, 0xCD, 0xC7, 0xC7, 0xCA, 0xD0, 0xD6 },
};

static inline uint16_t obj_get_u16(const struct obj_node *obj, int off)
{
    return (uint16_t)(((uint16_t)obj->b.work0[off] << 8) |
                      (uint16_t)obj->b.work0[off + 1]);
}

static inline void obj_set_u16(struct obj_node *obj, int off, uint16_t v)
{
    obj->b.work0[off] = (uint8_t)(v >> 8);
    obj->b.work0[off + 1] = (uint8_t)(v & 0xFFu);
}

/* func_060226B0 */
static void player_read_pad(struct player_state *ps, const struct pad_state *pad)
{
    if ((ps->flags & 32u) != 0u) {
        return;
    }
    ps->held = pad->held;
    ps->trig = pad->trig;
    ps->analog_buf[0] = pad->pad_type;
    ps->analog_buf[1] = pad->analog[0];
    ps->analog_buf[2] = pad->analog[1];
    ps->analog_buf[3] = pad->analog[2];
    ps->analog_buf[4] = pad->analog[3];

    if (pad->pad_type == 7u || pad->pad_type == 5u) {
        uint16_t dir = 0u;
        uint8_t ax = pad->analog[0];
        uint8_t ay = pad->analog[1];
        if (ax < 96u) {
            dir = 4u;
        } else if (ax >= 160u) {
            dir = 8u;
        }
        if (ay < 96u) {
            dir |= 1u;
        } else if (ay >= 160u) {
            dir |= 2u;
        }
        ps->held = (uint16_t)((ps->held & 0xFFF0u) | dir);
        ps->trig = (uint16_t)(ps->trig & 0xFFF0u);
    }
}

/* func_06024172 + func_060242B0 */
static void player_dash_and_thrust(struct player_state *ps)
{
    if (ps->dash_state < 0) {
        /* Cooldown / no-gauge drill dash (func_060242B0) */
        ps->dash_timer--;
        if (ps->dash_timer == 0u) {
            ps->dash_timer = 30u;
            if ((ps->dash_state & 2) != 0) {
                goto end_dash;
            }
            ps->dash_state &= 0x7F;
            if ((int8_t)ps->boost_gauge <= 0 || ps->anim.motion_req == 0x0064) {
                goto end_dash;
            }
        }
        goto dash_accel;
    }

    if (ps->dash_state == 0) {
        if (ps->morph_id != -119 && (ps->flags & 128u) == 0u &&
            (ps->trig & 112u) != 0u && ps->anim.motion_req != 51) {
            uint8_t btn = (uint8_t)(ps->trig & 112u);
            ps->dash_timer = 30u;
            if ((int8_t)ps->boost_gauge > 0) {
                ps->boost_gauge--;
                ps->dash_state = (int8_t)(btn | 1u);
                ps->morph_id = 1;
                ps->anim.motion_req = 51;
                ps->anim.alt_next = 51;
                return;
            }
            ps->dash_state = (int8_t)(btn | 130u);
            ps->anim.motion_req = 51;
            ps->anim.alt_next = 23;
            return;
        }
        if ((ps->held & 15u) != 0u) {
            int32_t acc = 0x00002000;
            int32_t th = ps->thrust + acc;
            if (th >= 0x00028000) {
                th -= acc;
                th -= (acc >> 4);
            }
            ps->thrust = th;
        }
        return;
    }

    /* Active drill-dash (ps->dash_state > 0) */
    {
        uint8_t btn_mask = (uint8_t)(ps->dash_state & 112);
        if ((ps->held & btn_mask) != 0u) {
            ps->dash_timer--;
            if (ps->dash_timer == 0u) {
                ps->dash_timer = 30u;
                if ((int8_t)ps->boost_gauge <= 0) {
                    goto end_dash;
                }
                ps->boost_gauge--;
            }
            goto dash_accel;
        }
    }

end_dash:
    ps->dash_state = 0;
    ps->dash_timer = 0;
    if ((ps->trick_state & 0xFFu) == 3u) {
        ps->morph_id = 11;
        ps->anim.alt_next = 100;
    } else {
        ps->morph_id = 0;
        ps->anim.alt_next = 23;
    }
    return;

dash_accel:
    {
        int32_t acc = 0x00004000;
        int32_t cap = ((ps->dash_state & 2) != 0) ? 0x00038000 : 0x00050000;
        int32_t th = ps->thrust + acc;
        if (th >= cap) {
            th -= acc;
            th -= (acc >> 6);
        }
        ps->thrust = th;
    }
}

/* func_06023A8A + func_06023C40 */
static void player_steer(struct player_state *ps, struct obj_node *obj)
{
    int16_t m = ps->anim.motion_req;
    if (m == 0x006D || m == 0x00F5 || m == 0x00FA ||
        (m >= 0x00D4 && m <= 0x00DF) || ps->steer_lock != 0u) {
        return;
    }

    if (ps->thrust == 0) {
        uint16_t rz_off = (uint16_t)((uint16_t)obj->b.rot_z + 0x0800u);
        if (rz_off <= 0x1000u) {
            if (m == 78 || m == 79) {
                return;
            }
            if (m == 54) {
                uint8_t low = (uint8_t)(ps->held & 0xFFu);
                if (low == 4u && obj->b.rot_x >= 0) {
                    ps->anim.motion_req = 78;
                    return;
                }
                if (low == 8u && obj->b.rot_x < 0) {
                    ps->anim.motion_req = 79;
                    return;
                }
            }
        }
    }

    uint16_t dir = (uint16_t)(ps->held & 15u);
    uint32_t target_u;
    int32_t step;

    if (dir == 0u) {
        /* func_06023C40: level out when idle with zero thrust */
        if (ps->dash_state != 0) {
            return;
        }
        target_u = ((ps->flight_flags & 1u) != 0u) ? 0x8000u : 0x0000u;
        step = 0x0200;
        if (ps->thrust != 0) {
            obj->b.rot_z = (int16_t)obj_get_u16(obj, 4);
            return;
        }
    } else {
        target_u = k_dpad_target_ang[dir];
        uint32_t cur_oct = (uint16_t)((uint16_t)obj->b.rot_z + 0x1000u) >> 13;
        uint32_t diff_oct = ((uint32_t)k_dpad_octant[dir] - cur_oct) & 7u;
        step = k_octant_turn_speed[diff_oct];

        if ((ps->flags & 97u) == 0u &&
            (ps->analog_buf[0] == 7u || ps->analog_buf[0] == 5u)) {
            int32_t ax = ((int32_t)ps->analog_buf[1] - 128) << 8;
            int32_t ay = ((int32_t)ps->analog_buf[2] - 128) << 8;
            int16_t a = math_atan2(ax, ay);
            target_u = (uint16_t)((uint16_t)(-a) - 0x4000u);
            step = 0x0400;
        }
        if (ps->dash_state != 0) {
            step = (int32_t)((uint32_t)step >> 3);
        }
    }

    if (ps->mode == 8u) {
        step <<= 1;
    }

    int16_t rot_x = obj->b.rot_x;
    uint32_t cur_u = obj_get_u16(obj, 4);
    if (cur_u != target_u) {
        uint32_t diff = (target_u - cur_u) & 0xFFFFu;
        if (diff >= 0x8000u) {
            if (diff != 0x8000u || rot_x < 0) {
                step = -step;
            }
        }
        int32_t before = (int32_t)cur_u - (int32_t)target_u;
        int32_t next_a = (int32_t)cur_u + step;
        int32_t after = next_a - (int32_t)target_u;
        int32_t cross = (before >= 0 ? 1 : 0) + (after >= 0 ? 1 : 0);
        if (cross == 1) {
            cur_u = target_u;
        } else {
            cur_u = (uint32_t)next_a & 0xFFFFu;
        }
    }
    obj_set_u16(obj, 4, (uint16_t)cur_u);
    obj->b.rot_z = (int16_t)cur_u;
}

/* func_060248A2 */
static void player_acro_flip(struct player_state *ps, struct obj_node *obj)
{
    int16_t rz = obj->b.rot_z;
    int16_t rx = obj->b.rot_x;
    int16_t m = ps->anim.motion_req;
    uint8_t hi_held = (uint8_t)(ps->held >> 8);
    uint8_t hi_trig = (uint8_t)(ps->trig >> 8);

    if ((hi_held & 24u) != 0u) {
        if (m == 80 || m == 81) {
            if ((hi_trig & 24u) != 0u) {
                ps->anim.motion_req = ((hi_trig & 8u) != 0u) ? 80 : 81;
            }
            return;
        }
        if (rz == 0 && (m == 54 || m == 0x00F8) && (hi_trig & 24u) != 0u) {
            ps->anim.motion_req = ((hi_trig & 8u) != 0u) ? 80 : 81;
            return;
        }
    }

    if ((rx & 0x7FFF) != 0) {
        if (ps->freeze == 0) {
            obj->b.rot_x = (int16_t)((uint16_t)rx + (uint16_t)((int32_t)ps->flip_speed << 8));
        }
        return;
    }

    if ((rz & 0x7FFF) != 0 && ((rz < 0 && rx < 0) || (rz >= 0 && rx >= 0))) {
        ps->flip_timer--;
        if (ps->flip_timer == 0u) {
            int8_t spd = ((obj_get_u16(obj, 6) & 112u) == 48u) ? -4 : 4;
            ps->flip_speed = spd;
            obj->b.rot_x = (int16_t)((uint16_t)rx + (uint16_t)((int32_t)spd << 8));
            ps->flip_timer = 60u;
        }
        return;
    }
    ps->flip_timer = 60u;
}

/* func_06024826 */
static void player_bank_delta(struct player_state *ps, const struct obj_node *obj)
{
    int32_t dy = (int32_t)(int16_t)((uint16_t)ps->prev_yaw - (uint16_t)obj->b.rot_y);
    ps->prev_yaw = obj->b.rot_y;
    dy <<= 5;
    int32_t step = 256;
    int32_t yb = ps->yaw_bank;
    if (dy >= 0) {
        if (yb != dy) {
            if (yb >= dy) {
                step = -step;
            }
            yb += step;
        }
    } else {
        if (yb < dy) {
            step = -step;
        }
        yb -= step;
    }
    ps->yaw_bank = (int16_t)yb;

    int32_t dr = (int32_t)ps->prev_roll - (int32_t)obj->b.rot_z;
    ps->prev_roll = obj->b.rot_z;
    if (obj->b.rot_x < 0) {
        dr = -dr;
    }
    int32_t dr_orig = dr;
    dr <<= 1;
    if (dr >= 0) {
        dr = (dr << 1) + dr_orig;
    }
    step = 256;
    int32_t rb = ps->roll_bank;
    if (dr >= 0) {
        if (rb != dr) {
            if (rb >= dr) {
                step = -step;
            }
            rb += step;
        }
    } else {
        if (rb < dr) {
            step = -step;
        }
        rb -= step;
    }
    ps->roll_bank = (int16_t)rb;
}

/* func_06024952 */
static void player_flight_pose(struct player_state *ps, struct obj_node *obj)
{
    uint32_t r5 = 0u;
    uint8_t r_val, l_val;
    uint8_t hi_held = (uint8_t)(ps->held >> 8);

    if ((ps->flags & 32u) == 0u && ps->analog_buf[0] == 7u) {
        r_val = ps->analog_buf[3];
    } else {
        r_val = ((hi_held & 8u) != 0u) ? 255u : 0u;
    }
    uint8_t r_cnt = 0u;
    if (r_val >= 1u) {
        r5 = 1u;
        r_cnt = ps->trig_hold[0];
        if (r_cnt < 32u && r_val >= 255u) {
            r_cnt++;
        }
    }
    ps->trig_hold[0] = r_cnt;

    if ((ps->flags & 32u) == 0u && ps->analog_buf[0] == 7u) {
        l_val = ps->analog_buf[4];
    } else {
        l_val = ((hi_held & 16u) != 0u) ? 255u : 0u;
    }
    uint8_t l_cnt = 0u;
    if (l_val >= 1u) {
        r5 += 2u;
        l_cnt = ps->trig_hold[1];
        if (l_cnt < 32u && l_val >= 255u) {
            l_cnt++;
            if (r_val >= 255u) {
                ps->trig_hold[1] = l_cnt;
                if (ps->trig_hold[0] < 32u && (ps->flags & 1u) == 0u &&
                    ps->thrust != 0 && ps->inertia >= 0x00018000 &&
                    ((ps->trig_hold[0] & 0x20u) == 0u && (ps->trig_hold[1] & 0x20u) == 0u)) {
                    /* Acroloop entry (.L06024B32) */
                    ps->trig_hold[0] = 0x20u;
                    ps->trig_hold[1] = 0x20u;
                    if (ps->dash_state != 0) {
                        ps->morph_id = -128;
                        ps->morph_timer = 0;
                        ps->anim.alt_next = 23;
                        ps->dash_state = 0;
                        ps->dash_timer = 0;
                    }
                    ps->mode = 24u;
                    ps->inertia += ps->thrust;
                    ps->thrust = 0;
                    int16_t mot = (ps->inertia >= 0x00080000) ? 38 : 37;
                    if (obj->b.rot_z >= 0 && obj->b.rot_x < 0) {
                        mot += 2;
                    }
                    ps->anim.motion_req = mot;
                    return;
                }
                goto check_pose;
            }
        }
    }
    ps->trig_hold[1] = l_cnt;

check_pose:
    if (ps->dash_state != 0) {
        return;
    }
    if (ps->trigger_bits == (uint8_t)r5) {
        if (r5 == 0u) {
            return;
        }
        int16_t cur_m = ps->anim.motion_req;
        if (cur_m != ps->anim.alt_next || (cur_m >= 0x00D4 && cur_m <= 0x00DF)) {
            return;
        }
        r5 = 0u;
    } else {
        ps->trigger_bits = (uint8_t)r5;
    }

    int16_t rz = obj->b.rot_z;
    if (obj->b.rot_x < 0) {
        rz = (int16_t)(-rz);
    }
    uint32_t sector = ((uint32_t)(uint16_t)rz >> 12) & 15u;
    int16_t want = k_flight_pose_tbl[r5 & 3u][sector];
    int16_t cur = ps->anim.motion_req;
    if (cur == want) {
        return;
    }
    if (cur >= 0x00C5 && cur <= 0x00E2) {
        ps->anim.alt_next = want;
        return;
    }
    ps->anim.motion_req = want;
    if (want >= 0x00D4 && want <= 0x00DF) {
        ps->anim.alt_next = want;
    } else {
        ps->anim.alt_next = k_flight_pose_tbl[0][sector];
    }
}

/* func_06024530 */
static void player_select_motion(struct player_state *ps, struct obj_node *obj)
{
    if (ps->motion_wait >= 0) {
        return;
    }
    int16_t m = ps->anim.motion_req;
    int16_t alt_reala = 0;

    if (m == 60) {
        alt_reala = 0x00FB;
        goto idle_check;
    }
    if (m == 61) {
        alt_reala = 0x00FC;
        goto idle_check;
    }
    if (m == 54 || m == 64) {
        alt_reala = 0x00F8;
        goto idle_check;
    }
    if ((m >= 23 && m <= 30) || m == 55 || m == 56 ||
        m == 0x00E7 || m == 0x00E8 || m == 0x00E9) {
        goto fly_check;
    }
    if (m == 0x00FB || m == 0x00FC || m == 0x00F8) {
        goto check_thrust_start;
    }
    if (m == 0x0033 || (m >= 0x00C5 && m <= 0x00E2)) {
        player_flight_pose(ps, obj);
        return;
    }
    ps->trigger_bits = 0;
    return;

idle_check:
    if ((obj_get_u16(obj, 6) & 112u) == 48u) {
        ps->anim.motion_req = alt_reala;
    }
check_thrust_start:
    if (ps->thrust == 0) {
        return;
    }
    ps->anim.motion_req = 23;
    ps->trigger_bits = 0;
    return;

fly_check:
    if ((ps->thrust & ~127) != 0) {
        player_flight_pose(ps, obj);
        return;
    }
    ps->anim.motion_req = ((obj_get_u16(obj, 6) & 112u) == 48u) ? 0x00F8 : 54;
    ps->trigger_bits = 0;
}

/* func_06023954 */
static void player_advance_pos(const struct player_state *ps, struct obj_node *obj)
{
    if ((ps->flags & 16u) != 0u) {
        return;
    }
    if ((ps->flags & 8u) == 0u) {
        obj->b.course_pos += math_fxmul((int32_t)obj->b.gfx, obj->b.vx);
        obj->b.y += math_fxmul((int32_t)obj->b.gfx, obj->b.vy);
        return;
    }
    int32_t s, c;
    math_sincos_fx((int16_t)((uint16_t)obj->b.rot_y + 0x4000u), &s, &c);
    int32_t dx = math_fxmul((int32_t)obj->b.gfx, obj->b.vx);
    obj->b.x += math_fxmul(dx, s);
    obj->b.z += math_fxmul(dx, c);
    obj->b.y += math_fxmul((int32_t)obj->b.gfx, obj->b.vy);
}

/* func_0602604C / func_0602604E */
static void player_skim_motion(struct player_state *ps, const struct obj_node *obj,
                               int16_t ofs)
{
    if (ps->mode != 0u) {
        return;
    }
    uint8_t st = ps->stage;
    if ((st & 1u) != 0u || st == 2u || st == 8u || st == 12u || st == 14u) {
        return;
    }
    int16_t ang = obj->b.rot_x;
    if (obj->b.rot_z >= 0) {
        ang = (int16_t)((uint16_t)ang + 0x8000u);
    }
    ang = (int16_t)((uint16_t)ang + (uint16_t)ofs);
    ps->anim.motion_req = (ang >= 0) ? 56 : 55;
}

/* func_06025E7E + func_0602641C */
static void player_terrain_clamp(struct player_state *ps, struct obj_node *obj,
                                 const struct path_table *pt,
                                 const uint8_t *grd_buf, uint32_t grd_size)
{
    int32_t f_back, c_back, f_fwd, c_fwd;

    if ((ps->flags & 9u) == 0u) {
        struct path_sample sp_fwd, sp_back;
        path_eval(pt, obj->b.course, obj->b.course_pos + (16 << 16), &sp_fwd);
        player_terrain_height(grd_buf, grd_size, sp_fwd.x, sp_fwd.z, &f_fwd, &c_fwd);
        path_eval(pt, obj->b.course, obj->b.course_pos - (16 << 16), &sp_back);
        player_terrain_height(grd_buf, grd_size, sp_back.x, sp_back.z, &f_back, &c_back);
    } else {
        int32_t s, c;
        math_sincos_fx((int16_t)(-(int16_t)((uint16_t)obj->b.rot_y + 0x4000u)), &s, &c);
        int32_t ox = math_fxmul(16 << 16, -s);
        int32_t oz = math_fxmul(16 << 16, -c);
        player_terrain_height(grd_buf, grd_size, obj->b.x + ox, obj->b.z + oz, &f_fwd, &c_fwd);
        player_terrain_height(grd_buf, grd_size, obj->b.x - ox, obj->b.z - oz, &f_back, &c_back);
    }

    int16_t floor_ang = (int16_t)((uint16_t)math_atan2(32 << 16, f_back - f_fwd) + 0x8000u);
    int16_t ceil_ang = math_atan2(32 << 16, c_back - c_fwd);

    if ((ps->flags & 16u) != 0u) {
        return;
    }

    int32_t floor_h = (f_fwd >= f_back) ? f_fwd : f_back;
    int32_t foot_clear = math_fxmul((int32_t)obj->b.gfx, 32 << 16);
    int32_t floor_pen = floor_h - (obj->b.y - foot_clear);
    if (floor_pen > 0) {
        obj->b.y += floor_pen;
        if (ps->dash_state == 0) {
            int16_t side = 0x4000;
            int16_t rel = (int16_t)((uint16_t)obj->b.rot_z + 0x8000u - (uint16_t)floor_ang);
            if (rel < 0) {
                side = (int16_t)(-side);
            }
            int16_t slid = (int16_t)((uint16_t)floor_ang - (uint16_t)side);
            obj_set_u16(obj, 4, (uint16_t)slid);
            ps->inertia_ang = slid;
            ps->pitch_ang = slid;
            player_skim_motion(ps, obj, (int16_t)0x8000u);
        } else {
            uint16_t cur = obj_get_u16(obj, 4);
            int16_t refl = (int16_t)((uint16_t)(floor_ang * 2) - (uint16_t)(cur + 0x8000u));
            obj_set_u16(obj, 4, (uint16_t)refl);
            obj->b.rot_z = refl;
            ps->inertia_ang = refl;
            ps->pitch_ang = refl;
            ps->hit_cooldown = 0;
            if ((obj_get_u16(obj, 6) & 112u) == 0u) {
                ps->anim.motion_req = 52;
            }
        }
    }

    int32_t ceil_h = (c_fwd < c_back) ? c_fwd : c_back;
    int32_t head_clear = math_fxmul((int32_t)obj->b.gfx, (int32_t)ps->head_height << 16);
    int32_t ceil_pen = ceil_h - (obj->b.y + head_clear);
    if (ceil_pen <= 0) {
        if (ceil_pen < 0) {
            obj->b.y += ceil_pen;
            if (ps->motion_wait < 0) {
                if (ps->dash_state == 0) {
                    int16_t side = 0x4000;
                    int16_t rel = (int16_t)((uint16_t)obj->b.rot_z + 0x8000u - (uint16_t)ceil_ang);
                    if (rel < 0) {
                        side = (int16_t)(-side);
                    }
                    if (ps->thrust != 0) {
                        int16_t slid = (int16_t)((uint16_t)ceil_ang - (uint16_t)side);
                        obj_set_u16(obj, 4, (uint16_t)slid);
                        ps->inertia_ang = slid;
                        ps->pitch_ang = slid;
                        player_skim_motion(ps, obj, 0);
                    }
                } else {
                    uint16_t cur = obj_get_u16(obj, 4);
                    int16_t refl = (int16_t)((uint16_t)(ceil_ang * 2) - (uint16_t)(cur + 0x8000u));
                    obj_set_u16(obj, 4, (uint16_t)refl);
                    obj->b.rot_z = refl;
                    ps->inertia_ang = refl;
                    ps->pitch_ang = refl;
                    ps->hit_cooldown = 0;
                    if ((obj_get_u16(obj, 6) & 112u) == 0u) {
                        ps->anim.motion_req = 52;
                    }
                }
            }
        }
        ps->grav_y = 0;
        ps->vel_extra = 0;
        if ((ps->thrust + ps->inertia) == 0 && obj->b.rot_z == 0 &&
            ps->stage != 12u && ps->stage != 14u) {
            if (ps->anim.motion_req == 0x00F8) {
                ps->anim.motion_req = 0x00FB;
            } else if (ps->anim.motion_req == 54) {
                ps->anim.motion_req = 60;
            }
        }
    }
}

void player_init_normal(struct player_state *ps, struct obj_node *obj,
                        const struct path_table *pt, uint8_t stage,
                        int32_t start_y)
{
    memset(ps, 0, sizeof(*ps));
    ps->stage = stage;
    ps->head_height = 34u;
    ps->boost_gauge = 40u;
    ps->motion_wait = -1;
    ps->anim.motion_cur = -1;
    ps->anim.motion_req = 54;

    obj->b.gfx = 0x00010000u; /* 1.0 time/size scale (func_060220A4) */
    obj->b.gouraud = 0x1801u; /* func_06021E2A */
    obj->b.course = 0;
    obj->b.course_pos = 0;
    obj->b.y = start_y;
    path_place_obj(pt, obj);
}

void player_update(struct player_state *ps, struct obj_node *obj,
                   const struct path_table *pt, const struct pad_state *pad,
                   const uint8_t *grd_buf, uint32_t grd_size,
                   const uint8_t *anim_dir, const uint8_t *plmot,
                   uint32_t plmot_size)
{
    /* func_06029B78: clear lock flags when waited motion starts */
    if (ps->motion_wait >= 0 && ps->motion_wait == ps->anim.motion_req) {
        ps->motion_wait = -1;
        ps->flags &= (uint8_t)~0x30u;
    }

    if ((ps->flags & 32u) == 0u) {
        player_read_pad(ps, pad);
    }

    if (ps->mode == 0u || ps->mode == 12u || ps->mode == 28u) {
        /* func_06022774: normal flight */
        player_dash_and_thrust(ps);

        /* func_06024606 -> func_06024612 */
        struct player_flight_state pf;
        pf.boost_timer = ps->boost_timer;
        pf.pitch_ang = ps->pitch_ang;
        pf.inertia_ang = ps->inertia_ang;
        pf.thrust = ps->thrust;
        pf.inertia = ps->inertia;
        pf.grav_y = ps->grav_y;
        pf.push_vx = ps->push_vx;
        pf.push_vy = ps->push_vy;
        pf.input_flags = ps->held;
        pf.min_y = 0;
        pf.max_y = 0;
        player_step_velocity(&pf, obj);
        ps->boost_timer = pf.boost_timer;
        ps->pitch_ang = pf.pitch_ang;
        ps->inertia_ang = pf.inertia_ang;
        ps->thrust = pf.thrust;
        ps->inertia = pf.inertia;
        ps->grav_y = pf.grav_y;
        ps->push_vx = pf.push_vx;
        ps->push_vy = pf.push_vy;

        player_steer(ps, obj);
        player_acro_flip(ps, obj);
        player_bank_delta(ps, obj);
        player_select_motion(ps, obj);
        player_advance_pos(ps, obj);

        /* func_06024BE0: invuln countdown + idle trick timer */
        uint8_t inv = (uint8_t)((uint32_t)obj->b.work64 >> 24);
        if (inv != 0u) {
            inv--;
            obj->b.work64 = (int32_t)(((uint32_t)obj->b.work64 & 0x00FFFFFFu) |
                                      ((uint32_t)inv << 24));
        }
        if (ps->trick_state == 0u) {
            if ((ps->stage & 1u) != 0u || ps->anim.motion_req != 0x003D) {
                ps->trick_state = 0u;
            }
        }

        if (ps->hit_cooldown != 0u) {
            ps->hit_cooldown--;
        }

        if ((ps->flags & 8u) == 0u) {
            path_place_obj(pt, obj);
        }

        /* func_06022E5C: animation step + terrain floor/ceiling clamp */
        if (anim_dir && plmot) {
            anim_step(&ps->anim, anim_dir, plmot, plmot_size,
                      &obj->b.rot_x, obj->b.rot_z, obj_get_u16(obj, 6));
        }
        player_terrain_clamp(ps, obj, pt, grd_buf, grd_size);
    }
}

/* -------------------------------------------------------------------------
 * Normal-stage DEMO setup & object handlers (func_0602E51E / lbl_0602E6E4)
 * ------------------------------------------------------------------------- */

void stage_cam_obj_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play_ctx *ctx = (struct stage_play_ctx *)user;
    if (!ctx || !ctx->cam || !ctx->player_obj) {
        return;
    }
    int32_t hy = ctx->use_player_y_for_cam ? ctx->player_obj->b.y : ctx->cam_height_y;
    cam_update_chase(ctx->cam, ctx->player_obj, hy, ctx->mtx, ctx->tcam);
}

void stage_player_obj_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play_ctx *ctx = (struct stage_play_ctx *)user;
    if (!ctx || !ctx->player || !ctx->gs || !ctx->path) {
        return;
    }
    player_update(ctx->player, obj, ctx->path, &ctx->gs->pad1,
                  ctx->grd_buf, ctx->grd_size,
                  ctx->anim_dir, ctx->plmot, ctx->plmot_size);
}

void stage_demo_init(struct stage_play_ctx *ctx, uint8_t stage,
                     const uint8_t *demo_buf, uint32_t demo_size,
                     int32_t start_y)
{
    game_init(ctx->gs);
    ctx->gs->stage = stage;
    ctx->gs->demo_mode = 1;
    ctx->gs->time_left = ((stage & 1u) == 0u) ? 0x0000EA24 : 0x00001C20;
    ctx->gs->user = ctx;
    game_demo_start(ctx->gs, demo_buf, demo_size, 0x0E10u);

    if (ctx->mtx) {
        mtx_init(ctx->mtx);
        mtx_push_identity(ctx->mtx);
    }

    int failed = 0;
    ctx->cam_obj = obj_alloc(&ctx->gs->objs, OBJ_LIST_CORE, &failed);
    ctx->cam_obj->handler = stage_cam_obj_handler;
    cam_init(ctx->cam, stage, 0);

    ctx->player_obj = obj_alloc(&ctx->gs->objs, OBJ_LIST_CORE, &failed);
    ctx->player_obj->handler = stage_player_obj_handler;
    player_init_normal(ctx->player, ctx->player_obj, ctx->path, stage, start_y);
}
