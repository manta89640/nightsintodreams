/* asm/game/06018D60.s (paths) and 06021E28.s (the player). */
#include "player.h"

#include <string.h>

#include "be.h"
#include "camera.h"
#include "mtx.h"
#include "player_draw.h"
#include "sfx.h"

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

/* func_06018D64: shortest signed course distance from (c1, p1) to (c2, p2). */
int32_t path_dist(const struct path_table *pt, int8_t c1, int32_t p1,
                  int8_t c2, int32_t p2)
{
    const uint8_t *list_base = prg_ptr(pt, pt->course_list_addr);
    if (!list_base) {
        return p2 - p1;
    }

    /* Forward search */
    int32_t fwd;
    if (c1 == c2 && p2 >= p1) {
        fwd = p2 - p1;
    } else {
        uint32_t visited = 0;
        uint8_t c = (uint8_t)c1;
        const uint8_t *desc = list_base + (uint32_t)c * 16u;
        fwd = rd_be32s(desc + 4) - p1;
        for (;;) {
            int8_t bflag = (int8_t)desc[11];
            uint8_t next;
            if (bflag >= 0 && (pt->branch_flags & (1u << (unsigned)bflag)) != 0u) {
                next = desc[13];
            } else {
                next = desc[12];
            }
            uint32_t bit = 1u << (next & 31u);
            if (visited & bit) {
                fwd = 0x7FFFFFFF;
                break;
            }
            visited |= bit;
            if ((int8_t)next == c2) {
                fwd += p2;
                break;
            }
            desc = list_base + (uint32_t)next * 16u;
            fwd += rd_be32s(desc + 4);
            if (fwd >= 0x04000000) {
                fwd = 0x7FFFFFFF;
                break;
            }
        }
    }

    /* Backward search */
    int32_t bwd;
    if (c1 == c2 && p1 >= p2) {
        bwd = p1 - p2;
    } else {
        uint32_t visited = 0;
        uint8_t c = (uint8_t)c1;
        const uint8_t *desc = list_base + (uint32_t)c * 16u;
        bwd = p1;
        for (;;) {
            int8_t bflag = (int8_t)desc[8];
            uint8_t prev;
            if (bflag >= 0 && (pt->branch_flags & (1u << (unsigned)bflag)) != 0u) {
                prev = desc[10];
            } else {
                prev = desc[9];
            }
            uint32_t bit = 1u << (prev & 31u);
            if (visited & bit) {
                bwd = 0x7FFFFFFF;
                break;
            }
            visited |= bit;
            desc = list_base + (uint32_t)prev * 16u;
            int32_t clen = rd_be32s(desc + 4);
            if ((int8_t)prev == c2) {
                bwd += clen - p2;
                break;
            }
            bwd += clen;
            if (bwd >= 0x04000000) {
                bwd = 0x7FFFFFFF;
                break;
            }
        }
    }

    return (bwd < fwd) ? -bwd : fwd;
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
 * The player handler and the child on foot (mode 4)
 * ------------------------------------------------------------------------- */

static inline int32_t shl(int32_t v, unsigned n)
{
    return (int32_t)((uint32_t)v << n);
}

static int16_t body_heading(const struct obj_node *obj)
{
    return (int16_t)(((uint16_t)obj->b.work0[4] << 8) | obj->b.work0[5]);
}

static void set_body_heading(struct obj_node *obj, int16_t v)
{
    obj->b.work0[4] = (uint8_t)((uint16_t)v >> 8);
    obj->b.work0[5] = (uint8_t)v;
}

/* obj+6: the player's form (0 NiGHTS; 1, 2 the children) and its
 * per-stage sub-form in the low byte. */
static uint8_t body_form(const struct obj_node *obj)
{
    return obj->b.work0[6];
}

static uint16_t body_word6(const struct obj_node *obj)
{
    return (uint16_t)(((uint16_t)obj->b.work0[6] << 8) | obj->b.work0[7]);
}

/* A signed angle in [-0x1000, 0x1000) is "level" for the child's slope
 * checks (the game's (a + 0x1000) < 0x2000, unsigned). */
static int slope_is_level(int32_t a)
{
    return (uint32_t)(a + 0x1000) < 0x2000u;
}

static const uint8_t *nights_at(const struct player_world *w, uint32_t addr, uint32_t len)
{
    if (addr < 0x06004000u || addr - 0x06004000u + len > w->nights_size) {
        return NULL;
    }
    return w->nights + (addr - 0x06004000u);
}

static const uint8_t *prg_at(const struct player_world *w, uint32_t addr, uint32_t len)
{
    const struct path_table *pt = w->path;
    if (addr < pt->prg_base || addr - pt->prg_base + len > pt->prg_size) {
        return NULL;
    }
    return pt->prg_buf + (addr - pt->prg_base);
}

/* func_06029B78: the input lock ends once the awaited motion starts. */
static void end_motion_wait(struct player_state *ps)
{
    if (ps->motion_wait >= 0 && ps->motion_wait == ps->anim.motion_req) {
        ps->motion_wait = -1;
        ps->flags &= 0xCFu;
    }
}

/* func_060226B0 */
static void read_pad(struct player_state *ps, const struct pad_state *pad)
{
    if (ps->flags & PLAYER_INPUT_LOCK) {
        return;
    }
    ps->held = pad->held;
    ps->trig = pad->trig;
    ps->pad_type = pad->pad_type;
    memcpy(ps->analog, pad->analog, 4);
    if (pad->pad_type != 7u && pad->pad_type != 5u) {
        return;
    }
    uint16_t dir;
    if (pad->analog[0] < 96u) {
        dir = 4;
    } else {
        dir = (pad->analog[0] >= 160u) ? 8 : 0;
    }
    if (pad->analog[1] < 96u) {
        dir |= 1;
    } else if (pad->analog[1] >= 160u) {
        dir |= 2;
    }
    ps->held = (uint16_t)((ps->held & 0xFFF0u) | dir);
    ps->trig = (uint16_t)(ps->trig & 0xFFF0u);
}

static int analog_pad(const struct player_state *ps)
{
    return !(ps->flags & PLAYER_INPUT_LOCK) && (ps->pad_type == 7u || ps->pad_type == 5u);
}

/* func_0602321C: the child's running speed. */
static void child_speed(struct player_state *ps)
{
    if (ps->motion_wait >= 0 || ps->action < 0) {
        return;
    }
    int32_t speed = ps->thrust;
    if (analog_pad(ps)) {
        if ((ps->held & 15u) == 0) {
            if (speed != 0) {
                if (ps->action == 0) {
                    ps->anim.motion_req = 0x9E;
                }
                ps->thrust = 0;
            }
            return;
        }
        int32_t ax = ((int32_t)ps->analog[0] - 128) << 8;
        int32_t ay = ((int32_t)ps->analog[1] - 128) << 8;
        int32_t sq = (int32_t)((int16_t)ax * (int16_t)ax) + (int32_t)((int16_t)ay * (int16_t)ay);
        if (sq <= 0) {
            sq = 0x7FFFFFFF;
        }
        speed = (int32_t)(math_sqrt((uint32_t)sq) << 2);
        if (ps->surface == 2) {
            if (speed >= 0x00010000) {
                speed = 0x00010000;
            }
        } else if (speed >= 0x00020000) {
            if (ps->thrust < 0x00020000) {
                speed = 0x00020000;
            } else {
                speed = ps->thrust;
                if (speed < 0x00030000) {
                    speed += 0x0100;
                }
            }
        }
        ps->thrust = speed;
        return;
    }

    if (ps->action == 0 && !slope_is_level(ps->heading)) {
        /* Uphill slows, downhill speeds up. */
        speed -= ps->heading >> 4;
        if (speed < 0x00030000) {
            ps->thrust = speed;
        }
    }
    if (ps->held & 15u) {
        if (ps->surface == 2) {
            speed += 0x0400;
            if (speed >= 0x00010000) {
                speed = 0x00010000;
            }
        } else if (speed >= 0x00020000) {
            if (speed < 0x00030000) {
                speed += 0x0100;
            }
        } else {
            speed += 0x0800;
            if (ps->action != 0) {
                speed += 0x0800;
            }
        }
        ps->thrust = speed;
        return;
    }
    if (speed == 0) {
        return;
    }
    speed -= 0x1000;
    if (speed <= 0) {
        ps->anim.motion_req = 0x9E;
        speed = 0;
    }
    ps->thrust = speed;
}

/* D_060231FC: the octant for each d-pad direction; D_0602320C: turn speed
 * by how many octants away it is. */
static const uint8_t dpad_octant[16] = { 0, 6, 2, 0, 4, 5, 3, 0, 0, 7, 1, 0, 0, 0, 0, 0 };
static const int16_t octant_turn[8] = { 0x0100, 0x0200, 0x0400, 0x0600, 0x0800, 0x0600, 0x0400, 0x0200 };

/* func_06023100: turns the child toward the stick, relative to the camera. */
static void child_turn(struct player_state *ps, struct obj_node *obj, const struct player_world *w)
{
    if (analog_pad(ps)) {
        int32_t ax = ((int32_t)ps->analog[0] - 128) << 8;
        int32_t ay = ((int32_t)ps->analog[1] - 128) << 8;
        set_body_heading(obj, (int16_t)((uint16_t)math_atan2(ax, ay) + (uint16_t)w->cam_yaw));
        return;
    }
    unsigned dir = ps->held & 15u;
    if (dir == 0) {
        return;
    }
    uint32_t target = (uint16_t)((dpad_octant[dir] << 13) + (uint16_t)w->cam_yaw);
    uint32_t cur_oct = (uint16_t)((uint16_t)body_heading(obj) + 0x1000u) >> 13;
    int32_t step = octant_turn[(dpad_octant[dir] - cur_oct) & 7u];
    step += (int32_t)((uint32_t)(0x00030000 - ps->thrust) >> 6);
    uint32_t cur = (uint16_t)body_heading(obj);
    if (cur != target) {
        if (((target - cur) & 0xFFFFu) >= 0x8000u) {
            step = -step;
        }
        int32_t next = (int32_t)cur + step;
        int crossed = ((int32_t)cur - (int32_t)target >= 0) + (next - (int32_t)target >= 0);
        cur = (crossed == 1) ? target : (uint32_t)next;
    }
    set_body_heading(obj, (int16_t)cur);
}

/* D_060234A6 / D_060234E6: running motions by slope (+0x80: the other
 * child). */
static const int16_t *run_motions(const struct player_world *w, int fast, int other_child)
{
    uint32_t addr = fast ? 0x060234E6u : 0x060234A6u;
    if (other_child) {
        addr += 0x80u;
    }
    return (const int16_t *)(const void *)nights_at(w, addr, 64);
}

/* func_06023372: the running motion and its speed. */
static void child_run_motion(struct player_state *ps, struct obj_node *obj,
                             const struct player_world *w)
{
    if (ps->motion_wait >= 0) {
        return;
    }
    int32_t speed = ps->thrust;
    if (speed == 0) {
        return;
    }
    if (!slope_is_level(ps->heading)) {
        speed -= ps->heading << 1;
    }
    int16_t m = ps->anim.motion_req;
    int running = m == 0x8C || m == 0xBB || m == 0xBC || m == 0xBD ||
                  (m >= 115 && m <= 120) || (m >= 122 && m <= 126) || m == 0x7F;
    if (!running) {
        if (m == 0x103) {
            return;
        }
        int16_t start = (body_word6(obj) >> 8 == 1) ? 115 : 0xBB;
        if (ps->surface == 2) {
            start = 0x8C;
        }
        ps->anim.motion_req = start;
        ps->walk_phase = 0;
    }
    int fast = speed >= 0x00024000;
    uint32_t rate = (uint32_t)((fast ? 0x01E1 : 0x03C3) * speed) >> 16;
    int16_t old_frame = ps->anim.frame;
    ps->walk_phase = (int32_t)(((uint32_t)ps->walk_phase + rate) & 0xFFFFu);
    int32_t f = (int32_t)((uint32_t)(60 * ps->walk_phase) >> 16);
    ps->anim.frame = (int16_t)f;
    int32_t adv = (int16_t)(f - old_frame);
    if (adv <= 0) {
        adv += 60;
    }
    const uint8_t *tbl = (const uint8_t *)run_motions(w, fast, obj->b.work0[6] != 1);
    unsigned idx = ((uint16_t)(ps->heading + 0x03FF) >> 10) & 62u;
    int16_t want = tbl ? (int16_t)be16(tbl + idx) : m;
    if (ps->surface == 2) {
        want = 0x8C;
    }
    if (ps->anim.motion_req == want) {
        return;
    }
    ps->anim.motion_req = want;
    ps->anim.motion_cur = -1;
    int32_t nf = ps->anim.frame + (adv << 2);
    while (nf >= 60) {
        nf -= 60;
    }
    ps->anim.frame = (int16_t)nf;
}

/* func_060235A6: starts a jump on a fresh jump button. */
static void child_jump(struct player_state *ps, struct obj_node *obj, uint8_t stage)
{
    if (!(ps->trig & 112u)) {
        return;
    }
    ps->action = 1;
    obj->b.draw_flags &= 0xF7u;
    if (stage != 8) {
        obj->b.vy = (int32_t)0xFFF90000;
        ps->anim.motion_req = 0x81;
        sfx_play(1, 1, 4);      /* 0x060235E0 */
    } else {
        /* Rubber: a higher bounce. */
        ps->action = 5;
        obj->b.vy = (int32_t)0xFFF70000;
        obj->b.y += obj->b.vy;
        ps->thrust += (int32_t)((uint32_t)ps->thrust >> 2);
        ps->anim.motion_req = 0x92;
        if (body_form(obj) == 2) {
            ps->anim.motion_req = 0xBF;
        }
        if (body_form(obj) == 1 || body_form(obj) == 2) {
            sfx_play(1, 2, 0);  /* 0x06023668, 0x06023694 */
        } else {
            sfx_play(1, 1, 4);  /* 0x0602363A */
        }
    }
    ps->dash = 0;
    ps->jump_kind = 4;
}

/* func_060236AC: in the air. Letting go of jump early cuts the rise; a
 * second press arms an 18-tick bounce. */
static void child_air(struct player_state *ps, struct obj_node *obj)
{
    if (ps->action <= 0) {
        ps->dash = 0;
        return;
    }
    if (obj->b.vy < 0) {
        if (obj->b.vy < (int32_t)0xFFFC8000 && !(ps->held & 112u)) {
            obj->b.vy = (int32_t)0xFFFC8000;
        }
        return;
    }
    int8_t t = ps->dash;
    if (t == 0) {
        if (!(ps->trig & 112u)) {
            return;
        }
        ps->action = (int8_t)((ps->action & 0x8F) | (ps->trig & 112u));
        t = 18;
    }
    ps->dash = (int8_t)(t - 1);
    if (!(ps->held & (uint8_t)(ps->action & 112))) {
        ps->dash = 0;
    }
}

/* func_06026314: landing. */
static void child_land(struct player_state *ps, struct obj_node *obj)
{
    if (ps->dash != 0) {
        /* func_06023716: a held jump bounces off the ground. */
        obj->b.draw_flags &= 0xF7u;
        if ((ps->action & 4) && ps->dash >= 9) {
            /* .L06023804: bouncing again while jump is still held high
             * goes higher. */
            ps->action = 13;
            obj->b.vy = (int32_t)0xFFF40000;
            obj->b.y += obj->b.vy;
            ps->thrust += (int32_t)((uint32_t)ps->thrust >> 1);
            ps->anim.motion_req = 0x93;
            ps->dash = 0;
            ps->jump_kind = 4;
            return;
        }
        ps->action = 5;
        obj->b.vy = (int32_t)0xFFF70000;
        obj->b.y += obj->b.vy;
        ps->thrust += (int32_t)((uint32_t)ps->thrust >> 2);
        ps->anim.motion_req = 0x92;
        ps->dash = 0;
        ps->jump_kind = 4;
        if (body_form(obj) == 2) {
            ps->anim.motion_req = 0xBF;
        }
        /* (stage 12, not in the port, has 3:25 for form 2: 0x060237EC) */
        if (body_form(obj) == 1 || body_form(obj) == 2) {
            sfx_play(1, 2, 0);  /* 0x06023790, 0x060237C2 */
        } else {
            sfx_play(1, 1, 4);  /* 0x06023764 */
        }
        return;
    }
    ps->action = 0;
    obj->b.vy = 0;
    obj->b.vx = 0;
    obj->b.rot_z = 0;
    if (ps->thrust < 0 || ps->thrust >= 0x00020000) {
        ps->thrust = (ps->thrust < 0) ? 0 : 0x00020000;
    }
    int16_t m = 0x85;
    if (ps->anim.motion_req == 0xAE) {
        m = 0xAC;
        ps->thrust = 0;
    }
    ps->anim.motion_req = m;
}

/* Offset (dist, 0) turned by the heading, as func_06026520/060265E8 do it:
 * sin and cos of (rot_y - 0x4000), or of rot_y, negated and scaled. */
static void ahead(int16_t ang, int32_t dist, int32_t *dx, int32_t *dz)
{
    int32_t s, c;
    math_sincos(ang, &s, &c);
    *dx = math_fxmul(dist, shl(-s, 2));
    *dz = math_fxmul(dist, shl(-c, 2));
}

/* func_060265E8: the slope along the heading, from the floors 16 units
 * either side (or GBR+0x24C = 0 while standing on a solid object, bit 3). */
static int16_t child_slope(const struct obj_node *obj, const struct player_world *w)
{
    if (obj->b.draw_flags & 8u) {
        return 0;
    }
    int32_t dx, dz, c1, f1, c2, f2;
    ahead(obj->b.rot_y, (int32_t)0xFFF00000, &dx, &dz);
    ground_height(w->ground, obj->b.x + dx, obj->b.z + dz, obj->b.y, &c1, &f1);
    ahead(obj->b.rot_y, 16 << 16, &dx, &dz);
    ground_height(w->ground, obj->b.x + dx, obj->b.z + dz, obj->b.y, &c2, &f2);
    (void)c1;
    (void)c2;
    return math_atan2(32 << 16, f2 - f1);
}

/* .L06025D52: onto its back, and the pad does nothing until it is up again. */
static void child_thrown(struct player_state *ps, struct obj_node *obj, int32_t thrust, int32_t vy)
{
    ps->anim.motion_req = 0xAE;
    ps->anim.motion_cur = 0;
    ps->motion_wait = 0x9E;
    ps->flags = PLAYER_INPUT_LOCK;
    ps->held = ps->trig = 0;
    ps->action = -127;
    ps->face[0] = 2;
    ps->thrust = thrust;
    obj->b.vy = vy;
}

/* What the ground does (func_06025A4C's table). */
enum surface { SURFACE_PLAIN, SURFACE_HURTS, SURFACE_DEEP, SURFACE_FIRST_STEPS, SURFACES = 9 };

/* 0xFF for a stage without them, -> 0x060259D4. */
static uint8_t surface_class(const struct player_world *w, int32_t x, int32_t z, int32_t y)
{
    uint32_t s = ground_surface(w->ground, x, z, y);
    const uint8_t *ptrs = nights_at(w, 0x060259D4u + (uint32_t)(w->gs->stage & 14) * 2u, 4);
    const uint8_t *cls = ptrs ? prg_at(w, be32(ptrs) + (s & 0xFFu), 1) : NULL;
    return cls ? *cls : 0xFF;
}

/* func_06025BF0: does a foot come down? Twice in 60 frames of the walk. */
static int child_steps(struct player_state *ps)
{
    if (ps->action != 0) {
        ps->step_frame = 1;
        return 0;
    }
    if (ps->thrust == 0)
        return 0;
    int16_t f = ps->anim.frame;
    uint8_t quarter = f >= 45 ? 45 : f >= 30 ? 30 : f >= 15 ? 15 : 0;
    if (quarter == ps->step_frame)
        return 0;
    ps->step_frame = quarter;
    return quarter == 0 || quarter == 30;
}

/* 0x06025C4E: the ground hurts the child, and throws it back where it came from; if it was
 * falling (func_060258A0) it only bounces. */
static void child_scalded(struct player_state *ps, struct obj_node *obj, const struct player_world *w)
{
    struct obj_body *b = &obj->b;
    b->x -= b->vx;
    b->z -= b->vz;
    int along_x = surface_class(w, b->x + b->vx, b->z, b->y) == SURFACE_HURTS;
    int along_z = surface_class(w, b->x, b->z + b->vz, b->y) == SURFACE_HURTS;
    int32_t away = along_x && b->vx < 0 ? -0x8000 : 0;
    if (along_z) {
        away += b->vz >= 0 ? -0x4000 : 0x4000;
        if (along_x)
            away = (int32_t)((uint32_t)away >> 1);
    }
    b->rot_y = (int16_t)away;
    if (ps->action & 2) {
        ps->action = -125;
        ps->anim.motion_req = ps->anim.motion_req == 0x8F ? 0x8F : 0x8E;
        b->rot_z = (int16_t)(b->rot_z + 0x8000);
    } else {
        int32_t back = ps->thrust >= 0 ? -2 : 2, up = -5;
        if (ps->motion_wait >= 0) {
            back = ps->action ? -1 : -4;
            up = ps->action ? -6 : -11;
        }
        child_thrown(ps, obj, back * 65536, up * 65536);
    }
    if (w->struck)
        *w->struck = 1;
    sfx_play(3, 1, 12);         /* 0x06025DA2 */
}

/* func_060259F4: the ground underfoot, and what it does. */
static void child_surface(struct player_state *ps, struct obj_node *obj, const struct player_world *w)
{
    /* The step's song; sand's, snow's and shallows' differ by the dream. */
    static const uint8_t songs[SURFACES - SURFACE_FIRST_STEPS] = { 0, 11, 20, 13, 17, 6 };
    uint8_t stage = w->gs->stage;
    if (stage == 12 || stage == 14 || (stage & 1))
        return;
    uint8_t cls = surface_class(w, obj->b.x, obj->b.z, obj->b.y);
    if (cls >= SURFACES)
        return;
    if (ps->action == 0)
        ps->surface = cls;
    switch (cls) {
    case SURFACE_PLAIN:         /* 0x06025DE8 */
        ps->surface = 0;
        if (ps->head_height != 34) {
            ps->head_height = 34;
            if (ps->anim.motion_req == 0x8C)
                ps->anim.motion_req = 0xBB;
        }
        break;
    case SURFACE_HURTS:
        child_scalded(ps, obj, w);
        break;
    case SURFACE_DEEP:          /* 0x06025C46 */
        ps->head_height = 0;
        break;
    default:
        if (child_steps(ps)) {
            unsigned song = songs[cls - SURFACE_FIRST_STEPS];
            if (cls == SURFACE_FIRST_STEPS)
                song = stage == 0 ? 13 : stage == 2 ? 19 : stage == 6 ? 14 : 0;
            if (song)
                sfx_play(cls == 7 ? 3 : 1, 3, song);    /* 0x06025A9A .. 0x06025BDA */
        }
        break;
    }
}

/* func_060261E8: keeps the child between the floor and ceiling. */
static void child_ground(struct player_state *ps, struct obj_node *obj,
                         const struct player_world *w)
{
    /* func_06026520: floor and ceiling here and 16 units ahead (it also
     * samples 32 ahead, which nothing here uses). */
    int32_t dx, dz;
    int32_t c0, f0, c2, f2;
    ahead((int16_t)(obj->b.rot_y - 0x4000), 16 << 16, &dx, &dz);
    ground_height(w->ground, obj->b.x + dx, obj->b.z + dz, obj->b.y, &c2, &f2);
    ground_height(w->ground, obj->b.x, obj->b.z, obj->b.y, &c0, &f0);
    int16_t floor_slope = math_atan2(16 << 16, f0 - f2);
    (void)c2;

    if (ps->flags & PLAYER_MOVE_LOCK) {
        return;
    }
    int32_t scale = (int32_t)obj->b.gfx;
    int32_t head = obj->b.y - math_fxmul(scale, 32 << 16);
    if (c0 - head > 0) {
        obj->b.y += c0 - head;
        obj->b.vy = 0;
    }
    if (obj->b.draw_flags & 8u) {
        if (ps->action != 0) {
            child_land(ps, obj);
        }
        return;
    }
    int32_t feet = obj->b.y + math_fxmul(scale, (int32_t)ps->head_height << 16);
    int32_t below = f0 - feet;
    if (ps->action != 0) {
        if (below < 0) {
            obj->b.y += below;
            if (obj->b.vy >= 0) {
                child_land(ps, obj);
            }
        }
    } else if (below >= (16 << 16)) {
        /* Walked off an edge. */
        ps->action = 1;
        obj->b.vy = 0;
        if (ps->motion_wait < 0) {
            ps->anim.motion_req = 0x83;
            ps->anim.motion_cur = 0;
        }
    } else {
        obj->b.y += below;
    }
    ps->heading = floor_slope;
}

/* func_06022F48 */
static void child_move(struct player_state *ps, struct obj_node *obj, const struct player_world *w)
{
    uint8_t stage = w->gs->stage;
    int32_t s, c;
    child_speed(ps);
    int on_ground = 0;
    if (ps->action != 0) {
        child_air(ps, obj);
    } else {
        child_jump(ps, obj, stage);
        on_ground = (ps->action == 0);
    }

    if (on_ground) {
        child_run_motion(ps, obj, w);
        if (ps->held & 15u) {
            child_turn(ps, obj, w);
            obj->b.rot_y = body_heading(obj);
        }
        if (ps->flags & PLAYER_MOVE_LOCK) {
            return;
        }
        int32_t slope = child_slope(obj, w);
        math_sincos((int16_t)(obj->b.rot_y - 0x4000), &s, &c);
        int32_t sx = shl(-s, 2), cz = shl(-c, 2);
        int16_t m = ps->anim.motion_req;
        int halve = (m == 0xA6 || m == 0xAC);

        /* Steep slopes push sideways, and the run slows uphill. */
        int32_t push = 0;
        if ((uint32_t)(slope + 0x1800) >= 0x3000u) {
            int32_t a = halve ? slope >> 1 : slope;
            push = -shl(a, 2);
        }
        int32_t speed = ps->thrust;
        if (!slope_is_level(ps->heading)) {
            int32_t a = halve ? ps->heading >> 1 : ps->heading;
            speed -= shl(a, 3);
        }
        int32_t vx = math_fxmul(speed, sx) - math_fxmul(push, cz);
        int32_t vz = math_fxmul(speed, cz) + math_fxmul(push, sx);
        vx = math_fxmul((int32_t)obj->b.gfx, vx);
        vz = math_fxmul((int32_t)obj->b.gfx, vz);
        obj->b.x += vx;
        obj->b.z += vz;
        obj->b.vx = vx;
        obj->b.vz = vz;
    } else {
        if (ps->action >= 0 && !(ps->action & 8) && (ps->held & 15u)) {
            child_turn(ps, obj, w);
            obj->b.rot_y = body_heading(obj);
        }
        if (ps->flags & PLAYER_MOVE_LOCK) {
            return;
        }
        math_sincos((int16_t)(obj->b.rot_y - 0x4000), &s, &c);
        int32_t vx = math_fxmul(ps->thrust, shl(-s, 2));
        int32_t vz = math_fxmul(ps->thrust, shl(-c, 2));
        vx = math_fxmul((int32_t)obj->b.gfx, vx);
        vz = math_fxmul((int32_t)obj->b.gfx, vz);
        obj->b.x += vx;
        obj->b.z += vz;
        obj->b.vx = vx;
        obj->b.vz = vz;
        obj->b.y += obj->b.vy;
        obj->b.vy += 0x3800;    /* gravity */
    }
    child_surface(ps, obj, w);
    child_ground(ps, obj, w);
}

/* func_0602B226: steps the face texture animation. Each form has a table:
 * a stride, then (texture slots and) pointers to scripts of stride-sized
 * steps: [ticks or -1 jump to script, -2 restart, -3 time-left ticks][next]. */
static void face_step(struct player_state *ps, const struct obj_node *obj,
                      const struct player_world *w)
{
    static const uint32_t tables[3] = { 0x0602B2E8u, 0x0602B308u, 0x0602B320u };
    unsigned form = (body_word6(obj) >> 4) & 3u;
    const uint8_t *tbl = nights_at(w, tables[form > 2 ? 2 : form], 2);
    if (!tbl) {
        return;
    }
    uint32_t stride = be16(tbl);
    uint32_t ptrs = tables[form > 2 ? 2 : form] + stride;
    for (int guard = 0; guard < 16; guard++) {
        uint8_t want = ps->face[0];
        if (want != ps->face[1]) {
            ps->face[1] = want;
            ps->face[2] = 0;
            ps->face[3] = 1;
        } else if (--ps->face[3] != 0) {
            return;
        }
        const uint8_t *p = nights_at(w, ptrs + (uint32_t)want * 4u, 4);
        if (!p) {
            return;
        }
        uint32_t script = be32(p);
        uint8_t step = ps->face[2];
        const uint8_t *s = nights_at(w, script + (uint32_t)step * stride, 2);
        if (!s) {
            return;
        }
        int8_t ticks = (int8_t)s[0];
        if (ticks == -2) {
            step = 0;
            s = nights_at(w, script, 2);
            ticks = (int8_t)s[0];
        } else if (ticks == -1) {
            ps->face[0] = s[1];
            continue;
        } else if (ticks == -3) {
            ticks = (int8_t)(uint8_t)w->gs->time_left;
        }
        ps->face[3] = (uint8_t)ticks;
        ps->face[2] = (uint8_t)(step + 1);
        /* The step's words after its two bytes: for each of the table's
         * texture slots, a byte offset into tex_vram_addr_table, or < 0 for
         * the slot's own pixels. Slots are byte offsets from D_060ECFF0. */
        if (w->tex) {
            uint32_t tbl = tables[form > 2 ? 2 : form];
            const uint8_t *st = nights_at(w, script + (uint32_t)step * stride + 2u, stride - 2u);
            const uint8_t *slots = nights_at(w, tbl + 2u, stride - 2u);
            for (uint32_t k = 0; st && slots && k < (stride - 2u) / 2u; k++) {
                int32_t e = ((int16_t)be16(slots + k * 2u) - 16) / 8;
                int16_t f = (int16_t)be16(st + k * 2u);
                if (e < 0 || e >= TEX_MODEL_MAX) {
                    continue;
                }
                struct tex_entry *te = &w->tex->model[e];
                te->srca = (f >= 0 && f / 2 < TEX_FRAMES_MAX) ? w->tex->frames[f / 2] : te->pad;
            }
        }
        return;
    }
}

/* ---- NiGHTS flight (mode 0, func_06022774) ---- */

/* D_06023C64, D_06023C84, D_06023C94: digital steering angle, octant, turn rate. */
static const uint16_t flight_dir_ang[16] = {
    0x0000, 0x0000, 0x8000, 0x0000, 0x4000, 0x2000, 0x6000, 0x4000,
    0xC000, 0xE000, 0xA000, 0xC000, 0x0000, 0x0000, 0x0000, 0x0000,
};
static const uint8_t flight_dir_oct[16] = {
    0, 0, 4, 0, 2, 1, 3, 0, 6, 7, 5, 0, 0, 0, 0, 0,
};
static const uint16_t flight_turn_rate[8] = {
    0x0100, 0x0200, 0x0400, 0x0600, 0x0800, 0x0600, 0x0400, 0x0200,
};

/* D_06024AB2: flight motion table [trigger_pose 0..3][angle_sector 0..15]. */
static const uint16_t flight_motion_tbl[4][16] = {
    { 0x1B, 0x1A, 0x18, 0x19, 0x19, 0x1E, 0x1C, 0x1B,
      0x1B, 0x1A, 0x1D, 0x18, 0x19, 0x19, 0x17, 0x1B },
    { 0xD4, 0xDA, 0xDA, 0xE0, 0xE0, 0xDD, 0xDD, 0xD7,
      0xD7, 0xD1, 0xCB, 0xC5, 0xC5, 0xC8, 0xCE, 0xD4 },
    { 0xD5, 0xDB, 0xDB, 0xE2, 0xE2, 0xDE, 0xDE, 0xD8,
      0xD8, 0xD2, 0xCC, 0xC6, 0xC6, 0xC9, 0xCF, 0xD5 },
    { 0xD6, 0xDC, 0xDC, 0xE1, 0xE1, 0xDF, 0xDF, 0xD9,
      0xD9, 0xD3, 0xCD, 0xC7, 0xC7, 0xCA, 0xD0, 0xD6 },
};

static uint16_t body_word4_u(const struct obj_node *obj)
{
    return (uint16_t)(((uint16_t)obj->b.work0[4] << 8) | obj->b.work0[5]);
}

static void set_body_word4(struct obj_node *obj, uint16_t v)
{
    obj->b.work0[4] = (uint8_t)(v >> 8);
    obj->b.work0[5] = (uint8_t)v;
}

/* D_0602B1EC: NiGHTS' texture slots that blink while dashing: per slot, its
 * byte offset from D_060ECFF8, then two frames' byte offsets into
 * tex_vram_addr_table; -1 ends. */
#define DASH_TEX_SLOTS 0x0602B1ECu

/* func_0602B168: while no morph runs, the slots show one frame or the other
 * by bit 1 of the dash timer. The second frame's loop branches back into the
 * first's, so only the first slot ever shows its second frame. */
static void dash_textures_blink(const struct player_state *ps, const struct obj_node *obj,
                                const struct player_world *w)
{
    uint8_t stage = w->gs->stage;
    if (!w->tex || (obj->b.work0[7] & 1u) || stage == 13 || stage == 15 || ps->anim.morph_timer) {
        return;
    }
    unsigned pick = (ps->dash_timer & 2u) ? 2u : 1u;
    for (uint32_t a = DASH_TEX_SLOTS;; a += 6u) {
        const uint8_t *e = nights_at(w, a, 6);
        if (!e || (int16_t)be16(e) < 0) {
            return;
        }
        int32_t slot = ((int16_t)be16(e) - 8) / 8;
        unsigned f = be16(e + pick * 2u) / 2u;
        if (slot < TEX_MODEL_MAX && f < TEX_FRAMES_MAX) {
            w->tex->model[slot].srca = w->tex->frames[f];
        }
        pick = 1;
    }
}

/* func_0602B1C6: the slots back to their own pixels. */
static void dash_textures_restore(const struct obj_node *obj, const struct player_world *w)
{
    if (!w->tex || (obj->b.work0[7] & 1u)) {
        return;
    }
    for (uint32_t a = DASH_TEX_SLOTS;; a += 6u) {
        const uint8_t *e = nights_at(w, a, 6);
        if (!e || (int16_t)be16(e) < 0) {
            return;
        }
        int32_t slot = ((int16_t)be16(e) - 8) / 8;
        if (slot < TEX_MODEL_MAX) {
            w->tex->model[slot].srca = w->tex->model[slot].pad;
        }
    }
}

static void flight_dash_stop(struct player_state *ps, const struct obj_node *obj,
                             const struct player_world *w)
{
    sfx_stop((body_word6(obj) & 0x70u) == 0x30u ? 3 : 1);  /* 0x0602427E, 0x0602429C */
    ps->dash = 0;
    ps->dash_timer = 0;
    if ((ps->trick & 0xFFu) == 3u) {
        ps->anim.morph_id = 11;
        ps->anim.alt_next = 100;
    } else {
        ps->anim.morph_id = 0;
        ps->anim.alt_next = 23;
    }
    dash_textures_restore(obj, w);
}

/* func_06024348: a dash cut short by grabbing something (and
 * func_06024354; its face and sound resets are drawing and sound). */
void player_dash_end(struct player_state *ps)
{
    ps->anim.morph_id = -128;
    ps->anim.morph_timer = 0;
    ps->anim.alt_next = 23;
    ps->dash = 0;
    ps->dash_timer = 0;
}

static void flight_dash_accel(struct player_state *ps)
{
    int32_t step = 0x00004000;
    int32_t cap = (ps->dash & 2) ? 0x00038000 : 0x00050000;
    int32_t t = ps->thrust + step;
    if (t >= cap) {
        t = (t - step) - (step >> 6);
    }
    ps->thrust = t;
}

/* func_06024172 / func_060242B0: drill dash and normal thrust buildup. */
static void flight_dash_step(struct player_state *ps, const struct obj_node *obj,
                             const struct player_world *w)
{
    uint8_t stock = w->dash_stock ? *w->dash_stock : 0;
    if (ps->dash < 0) {
        /* func_060242B0: forced/no-stock dash countdown */
        if (!(ps->dash & 2)) {
            dash_textures_blink(ps, obj, w);
        }
        uint8_t t = (uint8_t)(ps->dash_timer - 1);
        ps->dash_timer = t;
        if (t == 0) {
            ps->dash_timer = 30;
            if (ps->dash & 2) {
                flight_dash_stop(ps, obj, w);
                return;
            }
            ps->dash = (int8_t)(ps->dash & 127);
            if ((int8_t)stock <= 0 || ps->anim.motion_req == 0x0064) {
                flight_dash_stop(ps, obj, w);
                return;
            }
        }
        flight_dash_accel(ps);
        return;
    }
    if (ps->dash == 0) {
        if (ps->anim.morph_id != -119 && (ps->flags & 0x80u) == 0u &&
            (ps->trig & 0x70u) != 0u && ps->anim.motion_req != 51) {
            uint8_t btns = (uint8_t)(ps->trig & 0x70u);
            ps->dash_timer = 30;
            if ((body_word6(obj) & 0x70u) == 0x30u) {
                sfx_play(3, 2, 2);      /* 0x060241D2 */
            } else {
                sfx_play(1, 1, 5);
            }
            if ((int8_t)stock > 0) {
                if (w->dash_stock) {
                    *w->dash_stock = (uint8_t)(stock - 1);
                }
                ps->dash = (int8_t)(btns | 1u);
                ps->anim.morph_id = 1;
                ps->anim.motion_req = 51;
                ps->anim.alt_next = 51;
                return;
            }
            ps->dash = (int8_t)(btns | 130u);
            ps->anim.motion_req = 51;
            ps->anim.alt_next = 23;
            return;
        }
        if ((ps->held & 0x0Fu) != 0u) {
            int32_t t = ps->thrust + 0x00002000;
            if (t >= 0x00028000) {
                t = (t - 0x00002000) - (0x00002000 >> 4);
            }
            ps->thrust = t;
        }
        return;
    }
    /* Holding dash button */
    uint8_t btns = (uint8_t)(ps->dash & 0x70u);
    if ((ps->held & btns) == 0u) {
        flight_dash_stop(ps, obj, w);
        return;
    }
    dash_textures_blink(ps, obj, w);   /* .L060242F0 */
    uint8_t t = (uint8_t)(ps->dash_timer - 1);
    ps->dash_timer = t;
    if (t == 0) {
        ps->dash_timer = 30;
        if ((int8_t)stock <= 0) {
            flight_dash_stop(ps, obj, w);
            return;
        }
        if (w->dash_stock) {
            *w->dash_stock = (uint8_t)(stock - 1);
        }
    }
    flight_dash_accel(ps);
}

/* func_06023A8A / func_06023C40: steer flight direction (obj+4, obj+26). */
static void flight_steer(struct player_state *ps, struct obj_node *obj)
{
    int16_t mreq = ps->anim.motion_req;
    if (mreq == 0x006D || mreq == 0x00F5 || mreq == 0x00FA ||
        (mreq >= 0x00D4 && mreq <= 0x00DF) || ps->steer_lock != 0u) {
        return;
    }
    if (ps->thrust == 0) {
        uint16_t rz = (uint16_t)(obj->b.rot_z + 0x0800);
        if (rz <= 0x1000u) {
            if (mreq == 78 || mreq == 79) {
                return;
            }
            if (mreq == 54) {
                uint8_t h = (uint8_t)(ps->held & 0xFFu);
                if (h == 4) {
                    if (obj->b.rot_x >= 0) {
                        ps->anim.motion_req = 78;
                        return;
                    }
                } else if (h == 8) {
                    if (obj->b.rot_x < 0) {
                        ps->anim.motion_req = 79;
                        return;
                    }
                }
            }
        }
    }

    uint16_t dir = ps->held & 0x0Fu;
    uint16_t target;
    int32_t rate;
    if (dir == 0u) {
        /* func_06023C40: no direction held */
        if (ps->dash != 0) {
            return;
        }
        target = (ps->flight_flags & 1u) ? 0x8000u : 0x0000u;
        rate = 0x0200;
        if (ps->thrust != 0) {
            obj->b.rot_z = (int16_t)body_word4_u(obj);
            return;
        }
    } else {
        target = flight_dir_ang[dir];
        uint32_t cur_oct = ((uint32_t)(uint16_t)(obj->b.rot_z + 0x1000) >> 13) & 7u;
        uint32_t diff_oct = ((uint32_t)flight_dir_oct[dir] - cur_oct) & 7u;
        rate = (int32_t)flight_turn_rate[diff_oct];
        if ((ps->flags & 97u) == 0u && (ps->pad_type == 7u || ps->pad_type == 5u)) {
            int32_t ax = ((int32_t)ps->analog[0] - 128) << 8;
            int32_t ay = ((int32_t)ps->analog[1] - 128) << 8;
            int16_t a = math_atan2(ax, ay);
            target = (uint16_t)(-(int32_t)a - 0x4000);
            rate = 0x0400;
        }
        if (ps->dash != 0) {
            rate >>= 3;
        }
    }
    if (ps->mode == PLAYER_MODE_BOUNCE) {
        rate <<= 1;
    }
    uint32_t cur = body_word4_u(obj);
    if (cur != (uint32_t)target) {
        uint32_t d = ((uint32_t)target - cur) & 0xFFFFu;
        if (d >= 0x8000u && !(d == 0x8000u && obj->b.rot_x >= 0)) {
            rate = -rate;
        }
        int32_t old_s = ((int32_t)cur - (int32_t)target) >= 0 ? 1 : 0;
        int32_t nxt = (int32_t)cur + rate;
        int32_t new_s = (nxt - (int32_t)target) >= 0 ? 1 : 0;
        if (old_s + new_s == 1) {
            cur = target;
        } else {
            cur = (uint32_t)nxt & 0xFFFFu;
        }
    }
    set_body_word4(obj, (uint16_t)cur);
    obj->b.rot_z = (int16_t)cur;
}

/* func_060248A2: L/R roll poses and upside-down flip timer. */
static void flight_flip_and_roll_pose(struct player_state *ps, struct obj_node *obj)
{
    int16_t rz = obj->b.rot_z;
    int16_t rx = obj->b.rot_x;
    int16_t mreq = ps->anim.motion_req;
    uint8_t hi_held = (uint8_t)(ps->held >> 8);
    if ((hi_held & 0x18u) != 0u) {
        if (mreq == 80 || mreq == 81) {
            uint8_t hi_trig = (uint8_t)(ps->trig >> 8);
            if ((hi_trig & 0x18u) != 0u) {
                ps->anim.motion_req = (hi_trig & 0x08u) ? 80 : 81;
            }
            return;
        }
        if (rz == 0 && (mreq == 54 || mreq == 0x00F8)) {
            uint8_t hi_trig = (uint8_t)(ps->trig >> 8);
            if ((hi_trig & 0x18u) != 0u) {
                ps->anim.motion_req = (hi_trig & 0x08u) ? 80 : 81;
                return;
            }
        }
    }
    if ((rx & 0x7FFF) != 0) {
        obj->b.rot_x = (int16_t)(rx + ((int32_t)ps->flip_speed << 8));
        return;
    }
    if ((rz & 0x7FFF) != 0 && ((rz < 0 && rx < 0) || (rz >= 0 && rx >= 0))) {
        uint8_t ft = (uint8_t)(ps->flip_timer - 1);
        ps->flip_timer = ft;
        if (ft != 0) {
            return;
        }
        int8_t sp = ((body_word6(obj) & 0x70u) == 0x30u) ? -4 : 4;
        ps->flip_speed = sp;
        obj->b.rot_x = (int16_t)(rx + ((int32_t)sp << 8));
    }
    ps->flip_timer = 60;
}

/* func_06024826: yaw_bank and roll_bank visual banking. */
static void flight_bank(struct player_state *ps, const struct obj_node *obj)
{
    int32_t dyaw = (int16_t)(ps->prev_yaw - obj->b.rot_y);
    ps->prev_yaw = obj->b.rot_y;
    dyaw <<= 5;
    int32_t yb = ps->yaw_bank;
    if (dyaw >= 0) {
        if (yb != dyaw) {
            yb += (yb >= dyaw) ? -0x0100 : 0x0100;
        }
    } else {
        yb -= (yb >= dyaw) ? 0x0100 : -0x0100;
    }
    ps->yaw_bank = (int16_t)yb;

    int32_t droll = (int32_t)ps->prev_roll - (int32_t)obj->b.rot_z;
    ps->prev_roll = obj->b.rot_z;
    if (obj->b.rot_x < 0) {
        droll = -droll;
    }
    int32_t droll_orig = droll;
    droll <<= 1;
    if (droll >= 0) {
        droll = (droll << 1) + droll_orig;
    }
    int32_t rb = ps->roll_bank;
    if (droll >= 0) {
        if (rb != droll) {
            rb += (rb >= droll) ? -0x0100 : 0x0100;
        }
    } else {
        rb -= (rb >= droll) ? 0x0100 : -0x0100;
    }
    ps->roll_bank = (int16_t)rb;
}

/* func_06024952: L/R trigger acrobatics and flight motion selection. */
static void flight_triggers(struct player_state *ps, struct obj_node *obj)
{
    int r5 = 0;
    uint8_t v0;
    if ((ps->flags & 32u) == 0u && ps->pad_type == 7u) {
        v0 = ps->analog[2];
    } else {
        v0 = ((ps->held >> 8) & 8u) ? 0xFFu : 0u;
    }
    uint8_t h0 = 0;
    if (v0 >= 1u) {
        r5 = 1;
        h0 = ps->trig_hold[0];
        if (h0 < 32u && v0 >= 0xFFu) {
            h0++;
        }
    }
    ps->trig_hold[0] = h0;

    uint8_t v1;
    if ((ps->flags & 32u) == 0u && ps->pad_type == 7u) {
        v1 = ps->analog[3];
    } else {
        v1 = ((ps->held >> 8) & 16u) ? 0xFFu : 0u;
    }
    uint8_t h1 = 0;
    int trig_boost = 0;
    if (v1 >= 1u) {
        r5 += 2;
        h1 = ps->trig_hold[1];
        if (h1 < 32u && v1 >= 0xFFu) {
            h1++;
            if (v0 >= 0xFFu) {
                ps->trig_hold[1] = h1;
                if (ps->trig_hold[0] < 32u && (ps->flags & 1u) == 0u &&
                    ps->thrust != 0 && ps->inertia >= 0x00018000 &&
                    ((ps->trig_hold[0] & 0x20u) == 0u && (ps->trig_hold[1] & 0x20u) == 0u)) {
                    ps->trig_hold[0] = 0x20u;
                    ps->trig_hold[1] = 0x20u;
                    trig_boost = 1;
                }
            } else {
                ps->trig_hold[1] = h1;
            }
        } else {
            ps->trig_hold[1] = h1;
        }
    } else {
        ps->trig_hold[1] = 0;
    }

    if (trig_boost) {
        /* .L06024B32: L+R loop/boost trick */
        if (ps->dash != 0) {
            ps->anim.morph_id = -128;
            ps->anim.morph_timer = 0;
            ps->anim.alt_next = 23;
            ps->dash = 0;
            ps->dash_timer = 0;
            sfx_stop((body_word6(obj) & 0x70u) == 0x30u ? 3 : 1);  /* 0x06024374, 0x06024394 */
        }
        ps->mode = 24;
        ps->inertia += ps->thrust;
        ps->thrust = 0;
        int16_t m = (ps->inertia >= 0x00080000) ? 38 : 37;
        int16_t add_z = 0x4000;
        if (obj->b.rot_z >= 0) {
            add_z = -0x4000;
            if (obj->b.rot_x >= 0) m += 2;
        } else if (obj->b.rot_x < 0) {
            m += 2;
        }
        ps->anim.motion_req = m;
        obj->b.rot_z = (int16_t)(obj->b.rot_z + add_z);
        sfx_play(1, 1, 9);      /* 0x06024B96 */
        return;
    }

    if (ps->dash != 0) {
        return;
    }
    if ((int)ps->trigger_pose == r5) {
        if (r5 == 0) {
            return;
        }
        int16_t mreq = ps->anim.motion_req;
        if (mreq != ps->anim.alt_next || (mreq >= 0x00D4 && mreq <= 0x00DF)) {
            return;
        }
        r5 = 0;
    } else {
        ps->trigger_pose = (uint8_t)r5;
    }
    int16_t rz = obj->b.rot_z;
    if (obj->b.rot_x < 0) {
        rz = (int16_t)(-rz);
    }
    uint32_t sec = ((uint32_t)(uint16_t)rz >> 12) & 15u;
    int16_t want = (int16_t)flight_motion_tbl[r5][sec];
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
        ps->anim.alt_next = (int16_t)flight_motion_tbl[0][sec];
    }
}

/* func_06024530: idle/flight motion transition + L/R triggers. */
static void flight_motion_and_triggers(struct player_state *ps, struct obj_node *obj)
{
    if (ps->motion_wait >= 0) {
        return;
    }
    int16_t m = ps->anim.motion_req;
    int16_t alt = 0;
    if (m == 60) alt = 0x00FB;
    else if (m == 61) alt = 0x00FC;
    else if (m == 54 || m == 64) alt = 0x00F8;

    if (alt != 0) {
        if ((body_word6(obj) & 0x70u) == 0x30u) {
            ps->anim.motion_req = alt;
        }
        if (ps->thrust != 0) {
            ps->anim.motion_req = 23;
            ps->trigger_pose = 0;
        }
        return;
    }
    if (m == 0x00FB || m == 0x00FC || m == 0x00F8) {
        if (ps->thrust != 0) {
            ps->anim.motion_req = 23;
            ps->trigger_pose = 0;
        }
        return;
    }
    if ((m >= 23 && m <= 30) || m == 55 || m == 56 ||
        m == 0x00E7 || m == 0x00E8 || m == 0x00E9) {
        if ((ps->thrust & ~127) == 0) {
            ps->anim.motion_req = ((body_word6(obj) & 0x70u) == 0x30u) ? 0x00F8 : 54;
            ps->trigger_pose = 0;
            return;
        }
        flight_triggers(ps, obj);
        return;
    }
    if (m == 0x0033 || (m >= 0x00C5 && m <= 0x00E2)) {
        flight_triggers(ps, obj);
        return;
    }
    if (m >= 0x00C5) {
        ps->trigger_pose = 0;
    }
}

/* func_06023954: integrate course_pos (or x/z) and y by scale * velocity. */
static void flight_integrate(const struct player_state *ps, struct obj_node *obj)
{
    if (ps->flags & PLAYER_MOVE_LOCK) {
        return;
    }
    int32_t sc = (int32_t)obj->b.gfx;
    if ((ps->flags & PLAYER_FREE_FLIGHT) == 0u) {
        obj->b.course_pos += math_fxmul(sc, obj->b.vx);
        obj->b.y += math_fxmul(sc, obj->b.vy);
        return;
    }
    int32_t s, c;
    math_sincos_fx((int16_t)(obj->b.rot_y + 0x4000), &s, &c);
    int32_t v = math_fxmul(sc, obj->b.vx);
    obj->b.x += math_fxmul(v, s);
    obj->b.z += math_fxmul(v, c);
    obj->b.y += math_fxmul(sc, obj->b.vy);
}

/* func_0602604E: skim pose when scraping ceiling/floor. */
static void flight_skim_pose(struct player_state *ps, const struct obj_node *obj,
                             const struct player_world *w, int16_t flip_bias)
{
    if (ps->mode != 0) {
        return;
    }
    uint8_t st = w->gs->stage;
    if ((st & 1u) != 0u || st == 2 || st == 8 || st == 12 || st == 14) {
        if (ps->anim.motion_req >= 0x00C5 && ps->anim.motion_req <= 0x00E2) {
            ps->anim.motion_req = 23;
        }
        return;
    }
    int16_t a = obj->b.rot_x;
    if (obj->b.rot_z >= 0) {
        a = (int16_t)(a + (int16_t)0x8000);
    }
    a = (int16_t)(a + flip_bias);
    ps->anim.motion_req = (a >= 0) ? 56 : 55;
}

/* func_060260A8: the floor or the ceiling ends a bounce. */
static int bounce_grounded(struct player_state *ps)
{
    if (!(ps->flight_flags >> 24))
        return 0;
    ps->flight_flags = 0;
    ps->mode = PLAYER_MODE_FLIGHT;
    return 1;
}

/* func_06025E7E / func_0602641C: flight floor & ceiling collision. */
static void flight_ground_collide(struct player_state *ps, struct obj_node *obj,
                                  const struct player_world *w)
{
    if (!w->ground || !w->path) {
        return;
    }
    int32_t fl_f, cl_f, fl_b, cl_b;
    if ((ps->flags & 9u) == 0u) {
        struct path_sample pf, pb;
        path_eval(w->path, obj->b.course, obj->b.course_pos + (16 << 16), &pf);
        ground_height(w->ground, pf.x, pf.z, obj->b.y, &fl_f, &cl_f);
        path_eval(w->path, obj->b.course, obj->b.course_pos - (16 << 16), &pb);
        ground_height(w->ground, pb.x, pb.z, obj->b.y, &fl_b, &cl_b);
    } else {
        int32_t s, c;
        math_sincos_fx((int16_t)(-(obj->b.rot_y + 0x4000)), &s, &c);
        s = -s; c = -c;
        int32_t dx = math_fxmul(16 << 16, s);
        int32_t dz = math_fxmul(16 << 16, c);
        ground_height(w->ground, obj->b.x + dx, obj->b.z - dz, obj->b.y, &fl_f, &cl_f);
        ground_height(w->ground, obj->b.x - dx, obj->b.z + dz, obj->b.y, &fl_b, &cl_b);
    }
    int16_t ceil_ang = (int16_t)(math_atan2(32 << 16, fl_b - fl_f) + (int16_t)0x8000);
    int16_t floor_ang = math_atan2(32 << 16, cl_b - cl_f);

    if (ps->flags & PLAYER_MOVE_LOCK) {
        return;
    }
    int32_t sc = (int32_t)obj->b.gfx;

    /* Floor/low-Y check (r6 = max(fl_f, fl_b) -> r4=fl_b, r6=fl_f in asm) */
    int32_t lo = (fl_f >= fl_b) ? fl_f : fl_b;
    int32_t pen_lo = lo - (obj->b.y - math_fxmul(sc, 32 << 16));
    if (pen_lo > 0) {
        obj->b.y += pen_lo;
        if (bounce_grounded(ps)) {
            ;
        } else if (ps->dash == 0) {
            int16_t diff = (int16_t)(obj->b.rot_z + (int16_t)0x8000 - ceil_ang);
            int16_t ofs = (diff >= 0) ? 0x4000 : -0x4000;
            int16_t ang = (int16_t)(ceil_ang - ofs);
            set_body_word4(obj, (uint16_t)ang);
            ps->inertia_ang = ang;
            ps->pitch_ang = ang;
            flight_skim_pose(ps, obj, w, (int16_t)0x8000);
        } else {
            int16_t ang = (int16_t)((ceil_ang << 1) - (int16_t)(body_word4_u(obj) + 0x8000u));
            set_body_word4(obj, (uint16_t)ang);
            obj->b.rot_z = ang;
            ps->inertia_ang = ang;
            ps->pitch_ang = ang;
            ps->hit_cooldown = 0;
            if ((body_word6(obj) & 0x70u) == 0u) {
                ps->anim.motion_req = 52;
            }
        }
    }

    /* Ceiling/high-Y check (r7 = min(cl_f, cl_b)) */
    int32_t hi = (cl_f >= cl_b) ? cl_b : cl_f;
    int32_t head = math_fxmul(sc, (int32_t)ps->head_height << 16);
    int32_t pen_hi = hi - (obj->b.y + head);
    if (pen_hi == 0) {
        ps->grav_y = 0;
        ps->vel_extra = 0;
    } else if (pen_hi < 0) {
        obj->b.y += pen_hi;
        if (bounce_grounded(ps)) {
            return;
        }
        if (ps->motion_wait < 0) {
            if (ps->dash == 0) {
                int16_t diff = (int16_t)(obj->b.rot_z + (int16_t)0x8000 - floor_ang);
                int16_t ofs = (diff >= 0) ? 0x4000 : -0x4000;
                if (ps->thrust != 0) {
                    int16_t ang = (int16_t)(floor_ang - ofs);
                    set_body_word4(obj, (uint16_t)ang);
                    ps->inertia_ang = ang;
                    ps->pitch_ang = ang;
                    flight_skim_pose(ps, obj, w, 0);
                }
            } else {
                int16_t ang = (int16_t)((floor_ang << 1) - (int16_t)(body_word4_u(obj) + 0x8000u));
                set_body_word4(obj, (uint16_t)ang);
                obj->b.rot_z = ang;
                ps->inertia_ang = ang;
                ps->pitch_ang = ang;
                ps->hit_cooldown = 0;
                if ((body_word6(obj) & 0x70u) == 0u) {
                    ps->anim.motion_req = 52;
                }
            }
            ps->grav_y = 0;
            ps->vel_extra = 0;
        }
    }
    if (pen_hi <= 0 && (ps->thrust + ps->inertia) == 0 && obj->b.rot_z == 0) {
        uint8_t st = w->gs->stage;
        if (st != 2 && st != 8 && st != 12 && st != 14 && (st & 1u) == 0u) {
            int16_t m = ps->anim.motion_req;
            if ((body_word6(obj) & 0x70u) == 0x30u) {
                if (m == 0x00F8) ps->anim.motion_req = 0x00FB;
            } else if (m == 54) {
                ps->anim.motion_req = 60;
            }
        }
    }
}

/* func_06024D8C (D_06024C60[4]): while the hurt motions play, NiGHTS
 * shrinks and grows back (obj+44 is his scale). */
static void trick_hurt(struct player_state *ps, struct obj_node *obj)
{
    int16_t m = ps->anim.motion_req;
    int16_t f = ps->anim.frame;
    if (m == 2 || m == 3 || m == 7) {
        return;
    }
    if (m == 8) {
        if (f >= 5) {
            ps->anim.morph_id = (f >= 21) ? 0 : 10;
        }
    } else if (m != 0xE6) {
        ps->anim.morph_id = 0;
        obj->b.gfx = 0x00010000u;
        ps->trick = 0;
        return;
    }
    if (f < 9) {
        return;
    }
    if (f < 17) {
        obj->b.gfx += 0x0800u;
    } else if (obj->b.gfx != 0x00010000u) {
        obj->b.gfx -= 0x0400u;
    }
}

/* func_06024E04 (D_06024C60[5]): the child, thrown down, is a mesh for three seconds. The
 * trick's other bytes: +60 the ticks, +62 which child. */
static void trick_thrown(struct player_state *ps, const struct obj_node *obj)
{
    unsigned ticks = (ps->trick >> 16) + 1;
    if (ticks == 1)
        ps->trick = (ps->trick & 0xFFu) | (uint32_t)obj->b.work0[6] << 8;
    ps->trick = (ps->trick & 0xFFFFu) | ticks << 16;
    if (ticks >= 0xB4)
        ps->trick = 0;
    if (ticks == 1 || ticks >= 0xB4)
        ps->meshed = !ps->meshed;
}

void player_common(struct player_state *ps, struct obj_node *obj,
                          const struct player_world *w)
{
    uint8_t inv = (uint8_t)((uint32_t)obj->b.work64 >> 24);
    if (inv != 0) {
        obj->b.work64 = (int32_t)(((uint32_t)obj->b.work64 & 0x00FFFFFFu) | ((uint32_t)(inv - 1) << 24));
    }
    if ((body_word6(obj) & 0x70u) == 0u) {
        anim_morph_step(w->morph, &ps->anim, body_word6(obj), w->mem);
    }
    face_step(ps, obj, w);
    if ((ps->trick & 15u) == 4u) {
        trick_hurt(ps, obj);
        return;
    }
    if ((ps->trick & 15u) == 5u) {
        trick_thrown(ps, obj);
        return;
    }
    if (ps->trick & 15u) {
        return;   /* the other trick moves (D_06024C60): not ported */
    }
    if (!(w->gs->stage & 1) && ps->anim.motion_req == 0x3D) {
        /* Idle long enough and NiGHTS gets bored: the high half counts. */
        uint16_t t = (uint16_t)((ps->trick >> 16) + 1);
        ps->trick = (ps->trick & 0xFFFFu) | ((uint32_t)t << 16);
        if ((int16_t)t >= 0x0708) {
            ps->anim.motion_req = 0x40;
        }
        return;
    }
    ps->trick = 0;
}

/* func_06024606 -> func_06024612 */
static void step_velocity(struct player_state *ps, struct obj_node *obj,
                          const struct player_world *w)
{
    struct player_flight_state pf;
    pf.boost_timer = ps->boost_timer;
    pf.pitch_ang = ps->pitch_ang;
    pf.inertia_ang = ps->inertia_ang;
    pf.thrust = ps->thrust;
    pf.inertia = ps->inertia;
    pf.grav_y = ps->grav_y;
    pf.push_vx = w->push_vx ? *w->push_vx : 0;
    pf.push_vy = w->push_vy ? *w->push_vy : 0;
    pf.input_flags = ps->held;
    player_step_velocity(&pf, obj);
    if (w->push_vx) *w->push_vx = 0;
    if (w->push_vy) *w->push_vy = 0;
    ps->boost_timer = pf.boost_timer;
    ps->pitch_ang = pf.pitch_ang;
    ps->inertia_ang = pf.inertia_ang;
    ps->thrust = pf.thrust;
    ps->inertia = pf.inertia;
    ps->grav_y = pf.grav_y;
}

static void flight_move(struct player_state *ps, struct obj_node *obj,
                        const struct player_world *w)
{
    flight_dash_step(ps, obj, w);
    step_velocity(ps, obj, w);
    flight_steer(ps, obj);
    flight_flip_and_roll_pose(ps, obj);
    flight_bank(ps, obj);
    flight_motion_and_triggers(ps, obj);
    flight_integrate(ps, obj);
}

/* func_0602448C: a burst of speed. */
int player_bounce(struct player_state *ps, struct obj_node *obj, const struct player_world *w, int down)
{
    static const int16_t motions[4] = { 0x21, 0x24, 0x23, 0x22 };  /* D_060261E0 */
    if (ps->dash != 0) {
        player_dash_end(ps);
        dash_textures_restore(obj, w);
        sfx_stop(1);                /* 0x060260FE */
    }
    int bouncing = ps->mode == PLAYER_MODE_BOUNCE;
    if (bouncing && (ps->flight_flags >> 8 & 0xFFu) != 0u) {
        return 0;
    }
    ps->flight_flags = 0xFF000200u | (ps->flight_flags & 0x00FF0000u) | (down ? 1u : 0u);

    /* From one bounce into the next, how NiGHTS is turned counts. */
    uint16_t angle = bouncing ? (uint16_t)(obj->b.rot_z + (down ? 0x8000 : 0) + 0x2000) : 0u;
    int32_t speed = (angle >= 0x4000u ? 6 : 8) << 16;
    if ((down ? -obj->b.vy : obj->b.vy) < 0) {
        return 0;                   /* on the way already */
    }
    obj->b.vy = down ? speed : -speed;
    unsigned edge = angle >> 14;
    if (edge) {
        ps->anim.morph_id = 13;
    }
    ps->anim.motion_req = motions[edge];
    obj->b.vx >>= 3;
    ps->mode = PLAYER_MODE_BOUNCE;
    obj->b.work0[0] = 0;
    obj->b.work0[1] = 1;
    obj->b.work0[2] = 0;
    obj->b.work0[3] = 0;
    ps->grav_y = 0;
    ps->vel_extra = 0;
    ps->thrust = 0;
    ps->inertia = 0;
    return edge ? 2 : 1;
}

/* func_060239DC: up, or down, slower and slower, steering from the top of it on. */
static void bounce_move(struct player_state *ps, struct obj_node *obj, const struct player_world *w)
{
    const int32_t slows = 0x1800, slow = 0x38000;
    flight_dash_step(ps, obj, w);
    if ((ps->flight_flags >> 8 & 0xFFu) != 0u) {
        ps->flight_flags -= 0x100u;
        if ((ps->flight_flags >> 8 & 0xFFu) != 0u) {
            return;
        }
    }
    int down = (ps->flight_flags & 0xFFu) != 0u;
    obj->b.vy += down ? -slows : slows;
    if (down ? obj->b.vy <= slow : obj->b.vy >= -slow) {
        if ((ps->anim.morph_id & 127) != 0) {
            anim_morph_to(w->morph, &ps->anim, 0, 8, body_word6(obj), w->mem);
        }
        flight_steer(ps, obj);
    }
    if (ps->held & 4u) {
        obj->b.vx -= 0x1000;
    }
    if (ps->held & 8u) {
        obj->b.vx += 0x1000;
    }
    flight_flip_and_roll_pose(ps, obj);
    flight_bank(ps, obj);
    flight_motion_and_triggers(ps, obj);
    if (ps->dash != 0) {
        ps->flight_flags = 0;
        ps->mode = PLAYER_MODE_FLIGHT;
    }
    flight_integrate(ps, obj);
}

static void player_boost(struct player_state *ps, int32_t boost)
{
    int32_t t = ps->thrust + boost;
    ps->thrust = (t >= 0x00050000) ? 0x00050000 : t;
    ps->inertia += (int32_t)((uint32_t)boost >> 1);
    ps->boost_timer = 15;
    ps->steer_lock = 0;
}

/* The flight half of func_060243A8 and func_0602441C: NiGHTS dashes off
 * in direction dir, in the given form and motion. */
static void launch_flight(struct player_state *ps, struct obj_node *obj,
                          int8_t morph, int16_t motion, int16_t dir, int32_t boost)
{
    ps->anim.morph_id = morph;
    ps->anim.motion_req = motion;
    ps->anim.alt_next = motion;
    if (ps->motion_wait >= 0) {
        ps->motion_wait = -1;
        ps->flags &= 0xCFu;
    }
    ps->dash_timer = 30;
    ps->dash = -15;
    ps->steer_lock = 0;
    if (ps->mode == PLAYER_MODE_HOLD) {
        /* func_06024F04: let go. */
        ps->held_obj->b.draw_flags &= (uint8_t)~2u;
    }
    ps->mode = PLAYER_MODE_FLIGHT;
    obj->b.rot_z = dir;
    set_body_word4(obj, (uint16_t)dir);
    ps->inertia_ang = dir;
    ps->pitch_ang = dir;
    player_boost(ps, boost);
}

/* (Both launches leave NiGHTS alone while its handler is func_060258A0 or
 * func_060250B6, which the port never uses.) */
void player_launch(struct player_state *ps, struct obj_node *obj, int16_t dir,
                   int32_t boost)
{
    if (ps->mode == PLAYER_MODE_CHILD) {
        return;
    }
    launch_flight(ps, obj, 11, 100, dir, boost);
}

void player_dash_launch(struct player_state *ps, struct obj_node *obj,
                        const struct obj_node *src, int32_t boost)
{
    if (ps->mode != PLAYER_MODE_CHILD) {
        launch_flight(ps, obj, 1, 51, src->b.rot_z, boost);
        return;
    }
    /* .L060244C8: the child is thrown along src's facing. */
    obj->b.rot_y = src->b.rot_y;
    obj->b.rot_z = (src->b.rot_z > 0) ? (int16_t)-src->b.rot_z : src->b.rot_z;
    int32_t s, c;
    math_sincos(src->b.rot_z, &s, &c);
    int32_t push = shl(-boost, 4);
    ps->thrust = math_fxmul(push, s);
    obj->b.vy = math_fxmul(push, c);
    ps->action = -127;
    ps->anim.motion_req = 0x8D;
    ps->anim.motion_cur = 0;
    if (ps->motion_wait >= 0) {
        ps->motion_wait = -1;
        ps->flags &= 0xCFu;
    }
    ps->face[0] = 3;
}

/* ---- Touching stage objects (func_060268F8) ---- */

void touch_add(struct touch_list *tl, struct obj_node *obj, int16_t radius,
               uint32_t flags)
{
    if (tl->count >= TOUCH_MAX) {
        return;
    }
    struct touch_point *tp = &tl->pt[tl->count++];
    tp->obj = obj;
    tp->x = (int16_t)((uint32_t)obj->b.x >> 16);
    tp->y = (int16_t)((uint32_t)obj->b.y >> 16);
    tp->z = (int16_t)((uint32_t)obj->b.z >> 16);
    tp->radius = radius;
    tp->flags = flags;
}

/* obj+7 bit 0: this is player 2. */
static int player_is_p2(const struct obj_node *obj)
{
    return (obj->b.work0[7] & 1u) != 0u;
}

/* func_06022C9C: where holding on puts NiGHTS: hold_radius - 32 out from
 * the held point along the course, at touch_angle. */
static void hold_place(struct player_state *ps, struct obj_node *obj,
                       const struct player_world *w)
{
    obj->b.rot_z = ps->touch_angle;
    int32_t s, c;
    math_sincos_fx(ps->touch_angle, &s, &c);
    int32_t r = shl(ps->hold_radius - 32, 16);
    int32_t along = math_fxmul(s, r);
    int32_t up = math_fxmul(c, r);
    struct path_sample at;
    path_eval(w->path, ps->hold_course, shl(ps->hold_pos[0], 16) + along, &at);
    ps->hold_x = at.x;
    ps->hold_y = shl(ps->hold_pos[2], 16) + up;
    ps->hold_z = at.z;
}

/* .L06026A2A: NiGHTS takes hold of the touched object (PLAYER_MODE_HOLD).
 * side is the touch angle relative to NiGHTS' roll, 0x3000 for TOUCH_GRAB. */
static void touch_grab(struct player_state *ps, struct obj_node *obj,
                       const struct player_world *w,
                       const struct touch_point *tp, uint16_t side)
{
    struct obj_node *o = tp->obj;
    ps->mode = PLAYER_MODE_HOLD;
    ps->held_obj = o;
    ps->hold_pos[0] = (int16_t)((uint32_t)o->b.course_pos >> 16);
    ps->hold_pos[1] = (int16_t)((uint32_t)o->b.x >> 16);
    ps->hold_pos[2] = (int16_t)((uint32_t)o->b.y >> 16);
    ps->hold_pos[3] = (int16_t)((uint32_t)o->b.z >> 16);
    ps->hold_course = o->b.course;
    ps->hold_spin = 0;
    uint8_t st = w->gs->stage;
    obj->b.work0[0] = 0;
    obj->b.work0[1] = (st == 13u || st == 15u) ? 0u : 1u;
    obj->b.work0[2] = 0;
    obj->b.work0[3] = 0;
    ps->hold_radius = tp->radius;
    ps->hold_flags = tp->flags;
    int16_t motion = (side >= 0x3000u) ? 1 : 0;
    if (tp->flags & TOUCH_RIDE) {
        motion = 48;
    }
    ps->anim.motion_req = motion;
    o->b.draw_flags |= 2u;
    sfx_play(1, 1, 7);          /* 0x06026A8E */
    hold_place(ps, obj, w);
}

/* func_060268F8: NiGHTS against the touch list. The first point inside
 * its radius counts: NiGHTS grabs it, or dashes through it (knocking it
 * away), or, touching it from the wrong side, rolls toward it. */
static void flight_touch(struct player_state *ps, struct obj_node *obj,
                         const struct player_world *w)
{
    const struct touch_list *tl = w->touch;
    if (((uint32_t)obj->b.work64 >> 24) != 0u || tl == NULL) {
        return;
    }
    int16_t px = (int16_t)((uint32_t)obj->b.x >> 16);
    int16_t py = (int16_t)((uint32_t)obj->b.y >> 16);
    int16_t pz = (int16_t)((uint32_t)obj->b.z >> 16);
    for (int32_t k = 0; k < tl->count; k++) {
        const struct touch_point *tp = &tl->pt[k];
        /* muls.w: only the low 16 bits of each difference count. */
        int16_t dx = (int16_t)(tp->x - px);
        int16_t dy = (int16_t)(tp->y - py);
        int16_t dz = (int16_t)(tp->z - pz);
        int32_t r2 = (int32_t)tp->radius * tp->radius;
        int32_t dx2 = (int32_t)dx * dx, dz2 = (int32_t)dz * dz, dy2 = (int32_t)dy * dy;
        if (dx2 >= r2 || dz2 >= r2 || dy2 >= r2 || dx2 + dz2 + dy2 >= r2) {
            continue;
        }
        uint16_t side = (uint16_t)((uint16_t)math_atan2(dx, dz) +
                                   (uint16_t)obj->b.rot_y + 0x4000u);
        int32_t h = (int32_t)math_sqrt((uint32_t)(dx2 + dz2));
        if (side < 0x8000u) {
            h = -h;
        }
        uint16_t ang = (uint16_t)((uint16_t)math_atan2(h, dy) + 0x4000u);
        ps->touch_angle = (int16_t)ang;
        if ((tp->flags & TOUCH_P2) != (player_is_p2(obj) ? TOUCH_P2 : 0u)) {
            return;
        }
        struct obj_node *o = tp->obj;
        if (ps->dash != 0) {
            if (tp->flags & TOUCH_DASH_GRAB) {
                player_dash_end(ps);
                touch_grab(ps, obj, w, tp, 0x3000u);
                return;
            }
            /* Knocked away at twice NiGHTS' speed. */
            o->b.vx = shl(obj->b.vx, 1);
            o->b.vy = shl(obj->b.vy, 1);
            o->b.draw_flags = (uint8_t)((o->b.draw_flags | 0x14u) & ~2u);
            return;
        }
        if (tp->flags & TOUCH_GRAB) {
            touch_grab(ps, obj, w, tp, 0x3000u);
            return;
        }
        side = (uint16_t)(ang - (uint16_t)obj->b.rot_z + 0x3000u);
        if (side < 0x6000u) {
            touch_grab(ps, obj, w, tp, side);
            return;
        }
        int16_t roll = (side >= 0xA000u) ? 0x0400 : -0x0400;
        obj->b.rot_z = (int16_t)(obj->b.rot_z + roll);
        uint16_t a = (uint16_t)obj->b.rot_z & 0xFC00u;
        set_body_word4(obj, a);
        ps->pitch_ang = (int16_t)a;
        return;
    }
}

/* ---- Holding on to an object (PLAYER_MODE_HOLD) ---- */

/* The mode letting go returns to: 32 for player 2 in stages 13 and 15. */
static uint8_t hold_flight_mode(const struct obj_node *obj, const struct player_world *w)
{
    uint8_t st = w->gs->stage;
    return (player_is_p2(obj) && (st == 15u || st == 13u)) ? 32u : PLAYER_MODE_FLIGHT;
}

/* func_06022C16: back on the course, as far along it from the held point
 * as NiGHTS is from it, before or after by which side NiGHTS is on. */
static void hold_back_on_course(struct player_state *ps, struct obj_node *obj,
                                const struct player_world *w)
{
    int32_t dx = shl(ps->hold_pos[1], 16) - obj->b.x;
    int32_t dz = shl(ps->hold_pos[3], 16) - obj->b.z;
    int32_t d2 = math_fxmul(dx, dx) + math_fxmul(dz, dz);
    uint16_t side = (uint16_t)((uint16_t)math_atan2(dx, dz) + (uint16_t)obj->b.rot_y + 0x4000u);
    int32_t d = shl((int32_t)math_sqrt((uint32_t)d2), 8);
    if (side < 0x8000u) {
        d = -d;
    }
    obj->b.course_pos = shl(ps->hold_pos[0], 16) + d;
    obj->b.course = ps->hold_course;
    if (w->path) {
        path_place_obj(w->path, obj);
    }
}

/* func_06022988 .L06022BB8: spun round once too often, or the object let go:
 * NiGHTS flies off the way it faces. */
static void hold_spin_out(struct player_state *ps, struct obj_node *obj,
                          const struct player_world *w)
{
    uint16_t a = (uint16_t)ps->touch_angle;
    obj->b.rot_z = (int16_t)a;
    a &= 0xFC00u;
    set_body_word4(obj, a);
    ps->inertia_ang = (int16_t)a;
    ps->pitch_ang = (int16_t)a;
    ps->anim.motion_req = 54;
    player_boost(ps, 0x00020000);
    ps->held_obj->b.draw_flags &= (uint8_t)~2u;
    ps->mode = hold_flight_mode(obj, w);
    hold_back_on_course(ps, obj, w);
}

/* func_06022988 .L060229AC: the held button is let go. */
static void hold_release(struct player_state *ps, struct obj_node *obj,
                         const struct player_world *w)
{
    struct obj_node *o = ps->held_obj;
    ps->mode = hold_flight_mode(obj, w);
    ps->hit_cooldown = 10;
    hold_back_on_course(ps, obj, w);
    if (ps->hold_flags & 8u) {
        /* Thrown back: input locked until motion 0x36. */
        ps->anim.motion_req = 0x54;
        ps->motion_wait = 0x36;
        ps->flags |= PLAYER_INPUT_LOCK;
        ps->held = 0;
        ps->trig = 0;
        memset(obj->b.work0, 0, 4);
        ps->thrust = 0;
        ps->inertia = 0x00020000;
        obj->b.work64 = (int32_t)(((uint32_t)obj->b.work64 & 0x00FFFFFFu) | (120u << 24));
        uint16_t a = (uint16_t)ps->touch_angle;
        obj->b.rot_z = (int16_t)a;
        a &= 0xFC00u;
        set_body_word4(obj, a);
        ps->pitch_ang = (int16_t)a;
        ps->inertia_ang = (int16_t)(a + 0x8000u);
    } else {
        /* Slung off in a dash. */
        ps->anim.morph_id = 1;
        ps->anim.motion_req = 51;
        ps->anim.alt_next = 51;
        player_boost(ps, 0x00060000);
        ps->dash_timer = 30;
        ps->dash = -15;
        if (w->sparkle)
            *w->sparkle = 24;
        uint16_t a = (uint16_t)ps->touch_angle;
        if (ps->hold_flags & TOUCH_RIDE) {
            a = (uint16_t)(a + 0x8000u);
        }
        obj->b.rot_z = (int16_t)a;
        a &= 0xFC00u;
        set_body_word4(obj, a);
        ps->inertia_ang = (int16_t)a;
        ps->pitch_ang = (int16_t)a;
    }
    obj->b.vx = 0;
    obj->b.vy = 0;
    step_velocity(ps, obj, w);
    if (o->b.draw_flags & 6u) {
        if (!(ps->hold_flags & TOUCH_RIDE)) {
            o->b.vx = shl(obj->b.vx, 1);
            o->b.vy = shl(obj->b.vy, 1);
        }
        o->b.draw_flags = (uint8_t)((o->b.draw_flags | 4u) & ~2u);
    }
    if ((body_word6(obj) & 0x70u) == 0x30u) {
        sfx_play(3, 2, 1);      /* 0x06022AE4 */
    } else {
        sfx_play(1, 1, 8);      /* 0x06022AE4 */
    }
}

/* func_06022988: holding on. NiGHTS swings round the object (faster with no
 * button held) until a held button is let go; a riding hold (TOUCH_RIDE)
 * follows the object instead. */
static void hold_move(struct player_state *ps, struct obj_node *obj,
                      const struct player_world *w)
{
    player_common(ps, obj, w);
    int32_t spin = 1, step = 0x0200;
    if (ps->dash == 0) {
        if (ps->trig & 0x70u) {
            ps->dash = (int8_t)(ps->trig & 0x70u);
        } else {
            spin = 2;
            step = 0x0400;
        }
    } else if ((ps->held & (uint16_t)(int16_t)ps->dash) == 0u) {
        hold_release(ps, obj, w);
        return;
    }
    struct obj_node *o = ps->held_obj;
    if (ps->hold_flags & TOUCH_RIDE) {
        if ((o->b.draw_flags & 6u) == 0u) {
            hold_spin_out(ps, obj, w);
            return;
        }
        ps->hold_pos[0] = (int16_t)((uint32_t)o->b.course_pos >> 16);
        ps->hold_pos[2] = (int16_t)((uint32_t)o->b.y >> 16);
        ps->hold_course = o->b.course;
        obj->b.rot_y = o->b.rot_y;
        hold_place(ps, obj, w);
        return;
    }
    if (ps->hold_flags & 1u) {
        spin = 3;
        step = 0x0600;
    }
    if (obj->b.rot_x < 0) {
        step = -step;
    }
    if (ps->anim.motion_req != 0) {
        step = -step;
    }
    ps->touch_angle = (int16_t)(ps->touch_angle - step);
    if (o->b.draw_flags & 6u) {
        o->b.rot_z = (int16_t)(o->b.rot_z + step);
    }
    if (ps->anim.motion_req == 0 || ps->anim.motion_req == 1) {
        int32_t n = (int8_t)ps->hold_spin + spin;
        ps->hold_spin = (uint8_t)n;
        ps->anim.frame = (int16_t)(((uint32_t)n >> 1) & 63u);
        if (n < 127 && (o->b.draw_flags & 6u)) {
            flight_bank(ps, obj);
            obj->b.work64 = (int32_t)(((uint32_t)obj->b.work64 & 0x00FFFFFFu) | (60u << 24));
            hold_place(ps, obj, w);
            return;
        }
    }
    hold_spin_out(ps, obj, w);
}

/* func_060289B0 and func_06028C94: while holding on, NiGHTS hangs from the
 * hold point by its hand. */
static void hold_hang(struct player_state *ps, struct obj_node *obj,
                      const struct player_world *w)
{
    if (ps->mode != PLAYER_MODE_HOLD || !w->mem) {
        return;
    }
    struct vec3 hand;
    player_hand_pos(w->mem, w->gs->stage, obj, ps, &hand);
    obj->b.x = ps->hold_x - hand.x;
    obj->b.y = ps->hold_y - hand.y;
    obj->b.z = ps->hold_z - hand.z;
}

void player_enter_flight(struct player_state *ps, struct obj_node *obj,
                         const struct player_world *w,
                         int32_t course_pos, int8_t course, int32_t y)
{
    /* func_06026880 */
    obj->b.work0[6] = 0;
    obj->b.work0[7] = 0;
    ps->mode = PLAYER_MODE_FLIGHT;
    ps->anim.motion_req = 22;
    obj->b.rot_x = 0;
    obj->b.rot_z = 0;
    set_body_word4(obj, 0);
    ps->steer_lock = 0;
    ps->flight_flags = 0;
    ps->flags = 0;
    ps->thrust = 0;
    ps->inertia = 0;
    ps->trick = 0;
    obj->b.work0[0] = 0;
    obj->b.work0[1] = 0;
    obj->b.work0[2] = 0;
    obj->b.work0[3] = 0;
    obj->b.vx = 0;
    obj->b.vy = 0;
    obj->b.vz = 0;
    ps->action = 0;
    ps->motion_wait = -1;
    ps->anim.morph_id = 0;
    obj->b.gfx = 0x00010000u;
    obj->b.course_pos = course_pos;
    obj->b.course = course;
    obj->b.y = y;
    ps->face[0] = 0;
    ps->face[1] = 1;
    face_step(ps, obj, w);
}

/* func_06024354 */
static void dash_cut(struct player_state *ps, const struct obj_node *obj, const struct player_world *w)
{
    if (ps->dash == 0)
        return;
    ps->dash = 0;
    ps->dash_timer = 0;
    dash_textures_restore(obj, w);
    sfx_stop((body_word6(obj) & 0x70u) == 0x30u ? 3 : 1);  /* 0x06024374, 0x06024394 */
}

/* func_06024F04 */
static void let_go(struct player_state *ps)
{
    if (ps->mode == PLAYER_MODE_HOLD)
        ps->held_obj->b.draw_flags &= (uint8_t)~2u;
    ps->mode = PLAYER_MODE_FLIGHT;
}

int player_hurt(struct player_state *ps, struct obj_node *obj, const struct player_world *w)
{
    /* func_0602543A */
    dash_cut(ps, obj, w);
    uint16_t form = body_word6(obj) & 0x70u;
    int16_t m = (obj->b.vx >= 0) ? 2 : 3;
    if (form == 0x30u) {
        m = (obj->b.vx >= 0) ? 0xE3 : 0xE4;
    }
    ps->anim.motion_req = m;
    ps->motion_wait = -1;
    ps->flags &= 0xCFu;
    if (form == 0x10u) {
        sfx_play(1, 2, 1);      /* 0x060254A0 */
    } else if (form == 0x20u) {
        sfx_play(1, 3, 8);      /* 0x060254A0 */
    } else if (form == 0x30u) {
        sfx_play(5, 2, 9);      /* 0x060254A0 */
    } else {
        sfx_play(1, 1, 38);     /* 0x060254A0 */
    }
    int clock = 0;
    if (w->gs->two_player == 0u && !player_is_p2(obj)) {
        clock = 1;              /* func_0601B1A4, by the caller */
    }
    if (ps->mode == PLAYER_MODE_HOLD) {
        /* func_06024F04: let go. */
        ps->held_obj->b.draw_flags &= (uint8_t)~2u;
        ps->mode = PLAYER_MODE_FLIGHT;
    }
    if (clock) {
        ps->mode = PLAYER_MODE_FLIGHT;
    }
    obj->b.work0[0] = 0;
    obj->b.work0[1] = 0;
    obj->b.work0[2] = 0;
    obj->b.work0[3] = 0;
    ps->thrust = 0;
    ps->inertia = 0;
    ps->grav_y = 0;
    ps->steer_lock = 0;
    ps->dash = 0;
    ps->anim.morph_id = 0;
    ps->face[0] = 1;
    ps->jump_kind = 120;
    obj->b.work64 = (int32_t)(((uint32_t)obj->b.work64 & 0x00FFFFFFu) | (0xB4u << 24));
    if ((ps->trick & 127u) == 0u) {
        ps->trick = 4;
    }
    return clock;
}

int player_hurt_step(struct player_state *ps, struct obj_node *obj, const struct player_world *w)
{
    /* lbl_0602552A */
    obj->b.course_pos += obj->b.vx;
    obj->b.y += obj->b.vy;
    obj->b.vx -= obj->b.vx >> 4;
    obj->b.vy -= obj->b.vy >> 4;
    int32_t a = obj->b.rot_z;
    if (a != 0) {
        a += (a >= 0) ? -0x400 : 0x400;
        a &= -0x400;
    }
    obj->b.rot_z = (int16_t)a;
    set_body_word4(obj, (uint16_t)a);
    ps->inertia_ang = (int16_t)a;
    ps->pitch_ang = (int16_t)a;
    if ((ps->flags & PLAYER_FREE_FLIGHT) == 0u && w->path) {
        path_place_obj(w->path, obj);
    }
    int done = 0;
    if (--ps->jump_kind == 0u) {
        ps->jump_kind = 64;
        done = 1;
    }
    player_common(ps, obj, w);
    /* func_06022E5C */
    if (w->anim_dir && w->plmot) {
        anim_step(&ps->anim, w->anim_dir, w->plmot, w->plmot_size,
                  &obj->b.rot_x, obj->b.rot_z, body_word6(obj));
    }
    flight_ground_collide(ps, obj, w);
    if (w->touch && !player_is_p2(obj)) {
        w->touch->count = 0;   /* func_06016818 */
    }
    return done;
}

void player_fall_start(struct player_state *ps, struct obj_node *obj, const struct player_world *w)
{
    struct obj_body *b = &obj->b;
    dash_cut(ps, obj, w);
    face_step(ps, obj, w);
    b->work64 = (int32_t)(((uint32_t)b->work64 & 0x00FFFFFFu) | (0xB4u << 24));
    b->rot_x = (int16_t)(b->rot_x & ~0x7FFF);
    int upright = b->rot_x < 0 ? -b->rot_z : b->rot_z;
    ps->anim.motion_req = upright > 0 ? 0x8F : 0x8E;
    ps->motion_wait = 0x9E;
    uint16_t form = body_word6(obj) & 0x70u;
    if (form == 0x30u)
        sfx_play(5, 2, 10);     /* 0x0602581E */
    else if (form != 0x10u)
        sfx_play(1, 1, 40);     /* 0x0602581E */
    let_go(ps);
    ps->flags = PLAYER_INPUT_LOCK;
    ps->held = ps->trig = 0;
    ps->anim.morph_id = -128;
    ps->steer_lock = 0;
    ps->trick = 0;
    ps->thrust = ps->inertia = ps->grav_y = 0;
    ps->flight_flags = 0;
    ps->action = 3;
    b->gfx = 0x00010000u;
    b->course = 0;
    store_be32(b->work0, (uint32_t)b->vx);    /* how fast it goes on, less every tick */
    b->vx = b->vz = 0;
    b->draw_flags &= (uint8_t)~8u;
    uint8_t child = player_stage_child(w->gs->stage);
    b->work0[6] = child;
    b->work0[7] = (uint8_t)(child << 4);
    face_step(ps, obj, w);
    ps->face[0] = 3;
}

/* func_06025E14: between the floor and the ceiling. */
static void fall_ground(struct player_state *ps, struct obj_node *obj, const struct player_world *w)
{
    struct obj_body *b = &obj->b;
    if (b->draw_flags & 8u) {       /* on something solid */
        if (ps->action != 0)
            ps->action = 0, b->vx = b->vy = 0;
        return;
    }
    int32_t ceil, floor;
    ground_height(w->ground, b->x, b->z, b->y, &ceil, &floor);
    int32_t head = b->y - (32 << 16);
    if (ceil > head) {
        b->y += ceil - head;
        b->vy = 0;
    }
    int32_t below = floor - (b->y + ((int32_t)ps->head_height << 16));
    if (below < 0 && b->vy >= 0) {
        ps->action = 0;
        b->vx = b->vy = 0;
        b->y += below;
    }
}

int player_fall_step(struct player_state *ps, struct obj_node *obj, const struct player_world *w)
{
    struct obj_body *b = &obj->b;
    int32_t s, c, speed = (int32_t)be32(b->work0);
    math_sincos_fx((int16_t)(b->rot_y + 0x4000), &s, &c);
    b->vx = math_fxmul(s, speed);
    b->vz = math_fxmul(c, speed);
    b->x += b->vx;
    b->z += b->vz;
    b->y += b->vy;
    b->vy += 0x1800;
    store_be32(b->work0, (uint32_t)(speed - (speed >> 6)));
    flight_bank(ps, obj);
    child_surface(ps, obj, w);
    fall_ground(ps, obj, w);
    int landed = ps->action == 0;
    if (landed) {
        int upright = b->rot_x < 0 ? -b->rot_z : b->rot_z;
        ps->anim.motion_req = upright >= 0 ? 0xAC : (body_word6(obj) & 0x70u) == 0x20u ? 0xC2 : 0xAB;
        ps->anim.pose.angles[2] = (int16_t)(-upright - 0x8000);
        b->rot_y = (int16_t)(b->rot_y - b->rot_x);
        set_body_word4(obj, (uint16_t)b->rot_y);
        ps->mode = PLAYER_MODE_CHILD;
        b->rot_x = b->rot_z = 0;
        ps->yaw_bank = ps->roll_bank = ps->heading = 0;
        store_be32(b->work0, 0);
        b->vx = b->vz = 0;
    }
    player_common(ps, obj, w);
    return landed;
}

void player_throw_down(struct player_state *ps, struct obj_node *obj, int16_t yaw)
{
    child_thrown(ps, obj, -6 * 65536, -4 * 65536);
    ps->trick = 5;
    obj->b.rot_y = yaw;
}

void player_update(struct player_state *ps, struct obj_node *obj,
                   const struct player_world *w)
{
    end_motion_wait(ps);
    if (!(ps->flags & PLAYER_INPUT_LOCK)) {
        read_pad(ps, &w->gs->pad1);
    }
    if (ps->mode == PLAYER_MODE_FLIGHT || ps->mode == PLAYER_MODE_BOUNCE) {
        if (ps->mode == PLAYER_MODE_FLIGHT) {
            flight_move(ps, obj, w);
        } else {
            bounce_move(ps, obj, w);
        }
        player_common(ps, obj, w);
        if (ps->hit_cooldown != 0u) {
            ps->hit_cooldown--;
        } else {
            flight_touch(ps, obj, w);
        }
        if ((ps->flags & PLAYER_FREE_FLIGHT) == 0u && w->path) {
            path_place_obj(w->path, obj);
        }
        if (w->anim_dir && w->plmot) {
            anim_step(&ps->anim, w->anim_dir, w->plmot, w->plmot_size,
                      &obj->b.rot_x, obj->b.rot_z, body_word6(obj));
        }
        hold_hang(ps, obj, w);
        flight_ground_collide(ps, obj, w);
        if (w->touch && !player_is_p2(obj)) {
            w->touch->count = 0;   /* func_06016818 */
        }
        return;
    }
    if (ps->mode == PLAYER_MODE_HOLD) {
        hold_move(ps, obj, w);
        /* func_06022E1C: as func_06022E5C, without the ground. */
        if (w->anim_dir && w->plmot) {
            anim_step(&ps->anim, w->anim_dir, w->plmot, w->plmot_size,
                      &obj->b.rot_x, obj->b.rot_z, body_word6(obj));
        }
        hold_hang(ps, obj, w);
        if (w->touch && !player_is_p2(obj)) {
            w->touch->count = 0;   /* func_06016818 */
        }
        return;
    }
    if (ps->mode == PLAYER_MODE_CHILD) {
        child_move(ps, obj, w);
        player_common(ps, obj, w);
    }
    /* func_06028904: the animation steps after the form's update. */
    if (w->anim_dir && w->plmot) {
        anim_step(&ps->anim, w->anim_dir, w->plmot, w->plmot_size,
                  &obj->b.rot_x, obj->b.rot_z, body_word6(obj));
    }
}

uint8_t player_stage_child(uint8_t stage)
{
    return (stage >> 1) & 1u ? 1 : 2;
}

void player_reset(struct player_state *ps, struct obj_node *obj)
{
    memset(ps, 0, sizeof(*ps));
    obj->b.vx = 0;
    obj->b.vy = 0;
    memset(obj->b.work0, 0, 6);
    ps->jump_kind = 64;
    obj->b.gfx = 0x00010000u;   /* time scale, 1.0 */
    ps->r12_56 = (int32_t)0xFFE00000;
    ps->head_height = 34;
    ps->motion_wait = -1;
}

void player_init(struct player_state *ps, struct obj_node *obj,
                 const struct player_world *w)
{
    uint8_t stage = w->gs->stage;
    /* func_06021E2A first snaps NiGHTS' morph buffers to NiGHTS' own form. */
    if (w->morph) {
        anim_morph_start(w->morph, w->mem, NIGHTS_PARTS, 1, body_word6(obj));
    }
    player_reset(ps, obj);

    /* func_06021E2A, as the stage loader (game mode 13) runs it */
    ps->flags |= PLAYER_MOVE_LOCK | PLAYER_INPUT_LOCK;
    obj->b.gouraud = 0x1801;
    uint8_t c = player_stage_child(stage);
    uint16_t w6 = (uint16_t)((c << 8) | (c << 4));
    obj->b.work0[6] = (uint8_t)(w6 >> 8);
    obj->b.work0[7] = (uint8_t)w6;
    ps->mode = PLAYER_MODE_CHILD;
    ps->anim.motion_req = 0x9E;
    /* func_0602B21E: face script 0, then one face step (in stage_*). */
    ps->face[0] = 0;
    ps->face[1] = 1;
    face_step(ps, obj, w);
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, (uint16_t)(v >> 16));
    put16(p + 2, (uint16_t)v);
}

void player_pack(const struct player_state *ps, uint8_t r12[64], uint8_t r13[64])
{
    memset(r12, 0, 64);
    memset(r13, 0, 64);
    r12[0] = ps->mode;
    r12[1] = ps->flags;
    r12[2] = (uint8_t)ps->dash;
    r12[3] = ps->steer_lock;
    r12[4] = ps->trigger_pose;
    r12[5] = ps->hit_cooldown;
    r12[6] = ps->jump_kind;
    r12[7] = ps->dash_timer;
    r12[8] = (uint8_t)ps->action;
    r12[9] = (uint8_t)ps->anim.morph_id;
    r12[10] = ps->anim.morph_timer;
    r12[11] = ps->anim.blend_timer;
    r12[12] = ps->flip_timer;
    r12[13] = (uint8_t)ps->flip_speed;
    put16(r12 + 14, ps->held);
    put16(r12 + 16, ps->trig);
    put16(r12 + 18, (uint16_t)ps->touch_angle);
    put16(r12 + 20, (uint16_t)ps->hold_radius);
    put16(r12 + 22, (uint16_t)ps->anim.motion_req);
    put16(r12 + 24, (uint16_t)ps->anim.motion_cur);
    put16(r12 + 26, (uint16_t)ps->anim.frame);
    put16(r12 + 28, (uint16_t)ps->motion_wait);
    put16(r12 + 30, (uint16_t)ps->anim.alt_next);
    /* r12+32 holds a pointer to held_obj, which the tests mask. */
    put32(r12 + 36, (uint32_t)ps->hold_x);
    put32(r12 + 40, (uint32_t)ps->hold_y);
    put32(r12 + 44, (uint32_t)ps->hold_z);
    put32(r12 + 48, ps->hold_flags);
    put32(r12 + 52, (uint32_t)ps->walk_phase);
    put32(r12 + 56, (uint32_t)ps->r12_56);
    put32(r12 + 60, ps->trick);

    r13[0] = ps->boost_timer;
    r13[1] = ps->hold_spin;
    r13[2] = ps->head_height;
    r13[3] = (uint8_t)ps->hold_course;
    put16(r13 + 4, (uint16_t)ps->heading);
    put16(r13 + 6, ps->surface);
    put16(r13 + 8, (uint16_t)ps->pitch_ang);
    put16(r13 + 10, (uint16_t)ps->inertia_ang);
    put16(r13 + 12, (uint16_t)ps->prev_yaw);
    put16(r13 + 14, (uint16_t)ps->yaw_bank);
    put16(r13 + 16, (uint16_t)ps->prev_roll);
    put16(r13 + 18, (uint16_t)ps->roll_bank);
    put16(r13 + 20, (uint16_t)ps->body_turn);
    for (int k = 0; k < 4; k++) {
        put16(r13 + 24 + 2 * k, (uint16_t)ps->hold_pos[k]);
    }
    put32(r13 + 32, (uint32_t)ps->vel_extra);
    put32(r13 + 36, (uint32_t)ps->grav_y);
    put32(r13 + 40, (uint32_t)ps->thrust);
    put32(r13 + 44, (uint32_t)ps->inertia);
    memcpy(r13 + 48, ps->face, 4);
    memcpy(r13 + 52, ps->trig_hold, 2);
    put32(r13 + 56, ps->flight_flags);
}
