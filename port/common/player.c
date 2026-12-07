/* Exact integer C port of path_eval (0x06018EB4), path_place_obj (0x06018E8C),
 * and NiGHTS flight velocity / course advancement (06021E28.s).
 */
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

/* Branch bitmask table D_06018CBE (16 entries: 1 << bit). */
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

static void eval_path_core(const struct path_table *pt,
                           int8_t course, int32_t pos,
                           int is_place_obj, int16_t cur_yaw,
                           struct path_sample *out)
{
    const uint8_t *list_base = prg_ptr(pt, pt->course_list_addr);
    if (!list_base) {
        memset(out, 0, sizeof(*out));
        return;
    }

    int8_t c = course;
    int32_t r3 = pos;
    const uint8_t *desc = list_base + (uint32_t)(uint8_t)c * 16u;
    int32_t clen = rd_be32s(desc + 4);

    /* Wrap / transition across connected courses (060191A8..0601922E / 0601936A..060193DE). */
    int guard;
    for (guard = 0; guard < 32; guard++) {
        if (r3 < 0) {
            int8_t bit = (int8_t)desc[8];
            int8_t nxt;
            if (bit >= 0 && (pt->branch_flags & branch_mask(bit)) != 0u) {
                nxt = (int8_t)desc[10];
            } else {
                nxt = (int8_t)desc[9];
                if (nxt < 0) {
                    r3 = 0;
                    break;
                }
            }
            c = nxt;
            desc = list_base + (uint32_t)(uint8_t)c * 16u;
            clen = rd_be32s(desc + 4);
            r3 += clen;
        } else if (r3 >= clen) {
            r3 -= clen;
            int8_t bit = (int8_t)desc[11];
            int8_t nxt;
            if (bit >= 0 && (pt->branch_flags & branch_mask(bit)) != 0u) {
                nxt = (int8_t)desc[13];
            } else {
                nxt = (int8_t)desc[12];
                if (nxt < 0) {
                    r3 = is_place_obj ? (clen - 0x00010000) : clen;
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
    out->course_pos = r3;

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
            if (is_place_obj) {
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
        if (accum > r3) {
            int32_t x1 = (int32_t)rd_be16s(seg + 0);
            int32_t z1 = (int32_t)rd_be16s(seg + 2);
            seg += 4;
            x0 <<= 16;
            z0 <<= 16;
            x1 <<= 16;
            z1 <<= 16;

            int16_t kind = rd_be16s(seg + 8);
            int32_t local_pos = r3 - (accum - slen);
            int32_t frac = sh2_divu64((int16_t)((uint32_t)local_pos >> 16),
                                      (uint32_t)local_pos << 16, slen);

            if (kind >= 0) {
                /* Straight segment */
                int16_t seg_yaw = rd_be16s(seg + 0);
                int16_t yaw = seg_yaw;
                if (is_place_obj && kind != 0) {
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
                out->x = x0 + sh2_fxmul(frac, x1 - x0);
                out->z = z0 + sh2_fxmul(frac, z1 - z0);
                out->yaw = yaw;
                return;
            } else {
                /* Circular arc segment */
                int32_t ang_start = rd_be32s(seg + 10);
                int32_t ang_span = rd_be32s(seg + 14);
                int32_t ang = ang_start + sh2_fxmul(frac, ang_span);
                int16_t yaw = (int16_t)ang;
                if (ang_span < 0) {
                    yaw = (int16_t)((uint16_t)yaw + 0x8000u);
                }
                int32_t s, cs;
                sh2_sincos_fx((int16_t)ang, &s, &cs);
                int32_t radius = (int32_t)rd_be16s(seg + 0) << 16;
                int32_t ox = (int32_t)rd_be16s(seg + 2) << 16;
                int32_t oz = (int32_t)rd_be16s(seg + 4) << 16;
                out->x = x0 + ox + sh2_fxmul(radius, s);
                out->z = z0 + oz + sh2_fxmul(radius, cs);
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
    eval_path_core(pt, course, course_pos, 0, 0, out);
}

void path_place_obj(const struct path_table *pt, struct obj_node *obj)
{
    struct path_sample s;
    eval_path_core(pt, obj->b.course, obj->b.course_pos, 1, obj->b.rot_y, &s);
    obj->b.course = s.course;
    obj->b.course_pos = s.course_pos;
    obj->b.x = s.x;
    obj->b.z = s.z;
    obj->b.rot_y = s.yaw;
}

/* Exact port of func_06024612 (06021E28.s lines 5393..5687). */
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
    sh2_sincos_14(pf->pitch_ang, &s, &c);
    int32_t neg_c = -c;
    int32_t g_delta = (int16_t)((uint32_t)((int32_t)(int16_t)neg_c * 0x1000) >> 16);
    if (pf->thrust != 0) {
        pf->thrust += g_delta;
        if (pf->thrust < 0) {
            pf->thrust = 0;
        }
    }

    sh2_sincos_fx(pf->pitch_ang, &s, &c);
    int32_t vx = sh2_fxmul(pf->thrust, -s);
    int32_t vy = sh2_fxmul(pf->thrust, -c);

    int16_t abs_ang = (pf->pitch_ang < 0) ? (int16_t)(-pf->pitch_ang) : pf->pitch_ang;
    sh2_sincos_14((int16_t)(abs_ang << 1), &s, &c);
    int32_t drag = sh2_fxmul((int32_t)0xFFFFF800u, s);
    pf->inertia += drag;
    if (pf->inertia < 0) {
        pf->inertia = 0;
    }

    sh2_sincos_fx(pf->inertia_ang, &s, &c);
    vx += sh2_fxmul(pf->inertia, -s);
    vy += sh2_fxmul(pf->inertia, -c);
    vy += pf->grav_y;

    vx += pf->push_vx;
    vy += pf->push_vy;
    pf->push_vx = 0;
    pf->push_vy = 0;

    obj->b.vx = vx;
    obj->b.vy = vy;

    /* Coasting/inertia relaxation toward thrust (060246F0..0602475E). */
    int32_t inrt = pf->inertia;
    int32_t step = (int32_t)(int16_t)((uint32_t)pf->thrust >> 8) * 2;
    if (pf->thrust < 0) {
        if (inrt >= pf->thrust) {
            inrt -= step;
        }
    } else {
        if (inrt < pf->thrust) {
            inrt += step;
        }
    }
    int32_t damp = sh2_fxmul(inrt, inrt) >> 9;
    if (inrt >= 0) {
        inrt -= damp;
        inrt -= 0x0100;
        if (inrt < 0) {
            inrt = 0;
        }
    } else {
        inrt += damp;
        inrt += 0x0100;
        if (inrt >= 0) {
            inrt = 0;
        }
    }
    pf->inertia = inrt;

    /* Inertia angle tracking toward pitch_ang (06024760..060247C8). */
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

    /* Total speed stored at @(0, r1) (obj->b.work0[0..3]). */
    uint32_t tot = (uint32_t)(pf->thrust + pf->inertia);
    obj->b.work0[0] = (uint8_t)(tot >> 24);
    obj->b.work0[1] = (uint8_t)(tot >> 16);
    obj->b.work0[2] = (uint8_t)(tot >> 8);
    obj->b.work0[3] = (uint8_t)(tot);

    /* Gravity/stall bias update (060247D0..06024820). */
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

void player_init_flight(struct player_flight_state *pf, struct obj_node *obj,
                        const struct path_table *pt, int8_t course,
                        int32_t course_pos, int32_t start_y)
{
    memset(pf, 0, sizeof(*pf));
    pf->min_y = 0x00100000;
    pf->max_y = 0x04000000;
    obj->b.course = course;
    obj->b.course_pos = course_pos;
    obj->b.y = start_y;
    path_place_obj(pt, obj);
}

void player_flight_step(struct player_flight_state *pf, struct obj_node *obj,
                        const struct path_table *pt, const struct pad_state *pad)
{
    /* Steering from 3D Control Pad analog stick (pad_type == 7) or D-pad. */
    int32_t dx = 0, dy = 0;
    if (pad->pad_type == 7u) {
        dx = (int32_t)pad->analog[0] - 0x80;
        dy = (int32_t)pad->analog[1] - 0x80;
    }
    if (dx > -12 && dx < 12 && dy > -12 && dy < 12) {
        pf->input_flags = 0;
    } else {
        pf->input_flags = 1;
        int16_t target_ang = sh2_atan2(dy << 16, dx << 16);
        int16_t cur_ang = obj->b.rot_z;
        sh2_angle_step_toward(&cur_ang, target_ang, 0x0600);
        obj->b.rot_z = cur_ang;
        obj->b.work0[4] = (uint8_t)((uint16_t)cur_ang >> 8);
        obj->b.work0[5] = (uint8_t)((uint16_t)cur_ang & 0xFFu);
        pf->inertia_ang = cur_ang;
        if (pf->thrust < 0x00030000) {
            pf->thrust += 0x0400;
        }
    }

    /* Dash button (A/B/C = bits 0..2 in held low byte) triggers boost. */
    if ((pad->held & 0x0070u) != 0u && pf->boost_timer == 0u) {
        pf->boost_timer = 8u;
    }

    player_step_velocity(pf, obj);

    obj->b.course_pos += obj->b.vx;
    obj->b.y += obj->b.vy;
    if (obj->b.y < pf->min_y) {
        obj->b.y = pf->min_y;
    }
    if (obj->b.y > pf->max_y) {
        obj->b.y = pf->max_y;
    }

    path_place_obj(pt, obj);
}
