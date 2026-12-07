/* asm/game/06018D60.s (paths) and 06021E28.s (the player). */
#include "player.h"

#include <string.h>

#include "be.h"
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
        if (ps->action & 4) {
            return;     /* .L06023804: not ported */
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
 * either side. (Standing on an object, obj+30 bit 3, the game takes GBR+0x24C
 * instead; not ported.) */
static int16_t child_slope(const struct obj_node *obj, const struct player_world *w)
{
    int32_t dx, dz, c1, f1, c2, f2;
    ahead(obj->b.rot_y, (int32_t)0xFFF00000, &dx, &dz);
    ground_height(w->ground, obj->b.x + dx, obj->b.z + dz, obj->b.y, &c1, &f1);
    ahead(obj->b.rot_y, 16 << 16, &dx, &dz);
    ground_height(w->ground, obj->b.x + dx, obj->b.z + dz, obj->b.y, &c2, &f2);
    (void)c1;
    (void)c2;
    return math_atan2(32 << 16, f2 - f1);
}

/* func_060259F4: the class of the ground underfoot. Only the footstep
 * sounds use it otherwise. */
static void child_surface(struct player_state *ps, const struct obj_node *obj,
                          const struct player_world *w, uint8_t stage)
{
    uint32_t s = ground_surface(w->ground, obj->b.x, obj->b.z, obj->b.y);
    if (stage == 12 || stage == 14 || (stage & 1)) {
        return;
    }
    const uint8_t *ptrs = nights_at(w, 0x060259D4u + (uint32_t)(stage & 14) * 2u, 4);
    const uint8_t *cls = ptrs ? prg_at(w, be32(ptrs) + (s & 0xFFu), 1) : NULL;
    if (cls && ps->action == 0) {
        ps->surface = cls[0];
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
    child_surface(ps, obj, w, stage);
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
        return;
    }
}

/* func_06024BE0: timers and the face, after any form's update. */
static void player_common(struct player_state *ps, struct obj_node *obj,
                          const struct player_world *w)
{
    uint8_t inv = (uint8_t)((uint32_t)obj->b.work64 >> 24);
    if (inv != 0) {
        obj->b.work64 = (int32_t)(((uint32_t)obj->b.work64 & 0x00FFFFFFu) | ((uint32_t)(inv - 1) << 24));
    }
    /* NiGHTS' vertex morph (form 0) is not ported: the children have none. */
    face_step(ps, obj, w);
    if (ps->trick & 15u) {
        return;   /* trick moves (D_06024C60): NiGHTS only, not ported */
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

void player_update(struct player_state *ps, struct obj_node *obj,
                   const struct player_world *w)
{
    end_motion_wait(ps);
    if (!(ps->flags & PLAYER_INPUT_LOCK)) {
        read_pad(ps, &w->gs->pad1);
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

/* D_06021F28: which child each dream starts with. */
static const uint8_t stage_child[12] = { 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1 };

void player_init(struct player_state *ps, struct obj_node *obj,
                 const struct player_world *w)
{
    uint8_t stage = w->gs->stage;
    /* func_060220A4 */
    memset(ps, 0, sizeof(*ps));
    obj->b.vx = 0;
    obj->b.vy = 0;
    memset(obj->b.work0, 0, 6);
    ps->jump_kind = 64;
    obj->b.gfx = 0x00010000u;   /* time scale, 1.0 */
    ps->r12_56 = (int32_t)0xFFE00000;
    ps->head_height = 34;
    ps->motion_wait = -1;
    ps->anim.motion_cur = 0;

    /* func_06021E2A, as the stage loader (game mode 13) runs it */
    ps->flags |= PLAYER_MOVE_LOCK | PLAYER_INPUT_LOCK;
    obj->b.gouraud = 0x1801;
    uint8_t c = stage_child[(stage >> 1) % 12u];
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
    put16(r12 + 22, (uint16_t)ps->anim.motion_req);
    put16(r12 + 24, (uint16_t)ps->anim.motion_cur);
    put16(r12 + 26, (uint16_t)ps->anim.frame);
    put16(r12 + 28, (uint16_t)ps->motion_wait);
    put16(r12 + 30, (uint16_t)ps->anim.alt_next);
    put32(r12 + 52, (uint32_t)ps->walk_phase);
    put32(r12 + 56, (uint32_t)ps->r12_56);
    put32(r12 + 60, ps->trick);

    r13[0] = ps->boost_timer;
    r13[2] = ps->head_height;
    put16(r13 + 4, (uint16_t)ps->heading);
    put16(r13 + 6, ps->surface);
    put16(r13 + 8, (uint16_t)ps->pitch_ang);
    put16(r13 + 10, (uint16_t)ps->inertia_ang);
    put16(r13 + 12, (uint16_t)ps->prev_yaw);
    put16(r13 + 14, (uint16_t)ps->yaw_bank);
    put16(r13 + 16, (uint16_t)ps->prev_roll);
    put16(r13 + 18, (uint16_t)ps->roll_bank);
    put32(r13 + 32, (uint32_t)ps->vel_extra);
    put32(r13 + 36, (uint32_t)ps->grav_y);
    put32(r13 + 40, (uint32_t)ps->thrust);
    put32(r13 + 44, (uint32_t)ps->inertia);
    memcpy(r13 + 48, ps->face, 4);
    memcpy(r13 + 52, ps->trig_hold, 2);
    put32(r13 + 56, ps->flight_flags);
}
