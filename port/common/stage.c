/* asm/game/0602E51C.s (stage loader), 06032444.s (the dream's opening),
 * 06017400.s (trail manager), 0602F104.s (game_frame). */
#include "stage.h"

#include <string.h>

#include "be.h"
#include "sfx.h"

#define TIME_LEFT_DREAM 0x0000EA24  /* D_0602F06C, even stages */

/* D_0602C070: where the child starts, per stage: x, y, z, course. */
static const int16_t start_pos[16][4] = {
    { 0x112C, 0x0825, 0x0AFC, 0 }, { 0x114B, 0x0940, 0x0AE8, 0 },
    { 0x1629, 0x0A19, 0x06C0, 0 }, { 0x114B, 0x0940, 0x0AE8, 0 },
    { 0x1D14, 0x05C9, 0x041D, 0 }, { 0x114B, 0x0940, 0x0AE8, 0 },
    { 0x0F2E, 0x027D, 0x0E3A, 0 }, { 0x114B, 0x0940, 0x0AE8, 0 },
    { 0x1412, 0x02EB, 0x0C9D, 0 }, { 0x114B, 0x0940, 0x0AE8, 0 },
    { 0x1221, 0x17E9, 0x09AF, 0 }, { 0x114B, 0x0940, 0x0AE8, 0 },
    { 0x3320, 0x0DE6, 0x2500, 11 }, { 0x114B, 0x0940, 0x0AE8, 0 },
    { 0x3320, 0x0DE6, 0x2500, 11 }, { 0x114B, 0x0940, 0x0AE8, 0 },
};

/* D_0603258C: the player's heading and the camera's yaw offset as the
 * opening starts, per even stage. */
static const uint16_t opening_view[8][2] = {
    { 0x8000, 0xC000 }, { 0x8000, 0xC000 }, { 0x8000, 0xC000 }, { 0x8000, 0xC000 },
    { 0x4000, 0x8000 }, { 0x4000, 0x8000 }, { 0xC000, 0x0000 }, { 0xC000, 0x0000 },
};

/* D_06033928: fixed camera position during the opening cutscene, per even stage. */
static const int16_t opening_cam_pos[6][3] = {
    { 0x0F80, 0x0A1B, 0x062D },
    { 0x155F, 0x08A8, 0x09AD },
    { 0x1B48, 0x0728, 0x08B0 },
    { 0x1431, 0x0422, 0x0EA1 },
    { 0x1910, 0x02E9, 0x0A05 },
    { 0x137D, 0x18E9, 0x04EF },
};

/* Ideya Palace (func_0603D8A0 / func_0603D9B6) world pose and course position
 * per even stage, after path_place_obj; it registers D_0603D910 as a solid box
 * every frame and dualizes the child into NiGHTS on entry. */
static const struct {
    int32_t x, y, z;
    int16_t rot_y;
    int8_t course;
    int32_t course_pos;
} palace_pose[6] = {
    { 0x0FFF3FC0, 0x092B0000, 0x0B400000, (int16_t)0x8000, 0, 0x00800000 },
    { 0x14AB0000, 0x0AD10000, 0x069D0000, 0x0000,          0, 0x004E0000 },
    { 0x1C05C99C, 0x06CB0000, 0x04C00000, 0x0000,          1, 0x00A80000 },
    { 0x0DB50000, 0x032E0000, 0x0DE00000, 0x0000,          2, 0x00D50000 },
    { 0x1454FF47, 0x04690000, 0x0B000000, 0x0000,          0, 0x01400000 },
    { 0x12000000, 0x18DC0000, 0x07DF0000, 0x4000,          0, 0x00BE0000 },
};

/* D_060338F8: each Ideya's starting angle offset around the child, per even stage. */
static const uint16_t ideya_ang_ofs[6][4] = {
    { 0xA000, 0x2001, 0xE001, 0x6002 },
    { 0xA000, 0x2001, 0xE001, 0x6000 },
    { 0xA000, 0x2000, 0xE000, 0x6000 },
    { 0xA000, 0x2000, 0xE000, 0x6000 },
    { 0xA000, 0x2000, 0xE000, 0x6000 },
    { 0xA000, 0x2000, 0xE000, 0x6000 },
};

/* func_06028904 and func_06028CC8, for the caller's draw target. The player
 * has light slot 0, every other body slot 1. */
static void draw_body(struct stage_play *sp, const struct obj_node *obj,
                      const struct player_state *ps, int slot)
{
    if (!sp->draw) {
        return;
    }
    struct player_draw_env env = {
        .mem = &sp->mem,
        .light_dir = sp->light.dir[slot],
        .light_ramp = sp->light.ramp[slot],
        .cam_yaw = sp->cam.gbr_yaw,
        .cam_pitch = sp->cam.pitch,
        .stage = sp->gs.stage,
        .draw_pass = sp->gs.draw_pass,
        .two_player = 0,
    };
    player_draw(sp->draw, &env, &sp->ms, obj, ps);
}

/* func_0604E2B8: the light manager, on draw ticks. */
static void light_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play *sp = user;
    if (sp->gs.draw_pass) {
        light_tick(&sp->light, sp->gs.debug_flags, sp->light2_dir);
    }
}

/* What each stage overlay's init sets the view to, per even stage: far clip
 * (whole units), fog start and scale, fog colour. */
static const struct {
    int16_t far_clip, fog_near, fog_scale;
    uint16_t r, g, b;
} stage_view[6] = {
    { 0x02A0, 0x0140, 0x0800, 0x0008, 0x0340, 0x7C00 },
    { 0x02A0, 0x0180, 0x0555, 0x0000, 0x0000, 0x5C00 },
    { 0x02A0, 0x0140, 0x0555, 0x0000, 0x0000, 0x0000 },
    { 0x02A0, 0x0140, 0x0555, 0x0004, 0x0180, 0x4000 },
    { 0x02A0, 0x0140, 0x0555, 0x000F, 0x03E0, 0x0000 },
    { 0x02A0, 0x0140, 0x0555, 0x0000, 0x0000, 0x4800 },
};

/* The stage overlay's light for the dream (PRG1P 0x060B027E, PRG3P 0x060B01CC,
 * ...), per even stage. */
static const uint8_t stage_light[6] = { 14, 15, 20, 23, 28, 29 };

/* The stage overlay's per-tick code, as far as the lights: func_0602CB08's
 * request (while the child waits and the palace's NiGHTS is out), then the
 * dream's own light. */
static void stage_lights_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play *sp = user;
    if (!sp->stage_lights_on) {      /* created during the first tick */
        sp->stage_lights_on = 1;
        return;
    }
    if (sp->dualized == 0 && sp->p2_spawned) {
        light_request(&sp->light, 0, 8, 90);
    }
    light_request(&sp->light, 0, stage_light[(sp->gs.stage >> 1) % 6u], 50);
}

static void cam_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play *sp = user;
    sp->cw.pad_trig = sp->gs.pad1.trig;
    sp->cw.look_x = sp->nightmaren.x;
    sp->cw.look_y = sp->nightmaren.y;
    sp->cw.look_z = sp->nightmaren.z;
    cam_follow(&sp->cam, sp->pl_obj, &sp->cw, &sp->ms);
}

static void player_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    /* On Rubber (stage 8), landscape_draw runs on obj_list_core right before
     * the player on every draw pass (odd ticks) and presses the bounce dent
     * into GRDRUBBE.BIN in RAM. */
    if (sp->gs.stage == 8 && sp->gs.game_mode == GAME_MODE_PLAY &&
        sp->land.grd && (sp->gs.tick_count & 1u) != 0u) {
        terrain_rubber_step(&sp->terrain, &sp->land,
                            sp->rubber.x, sp->rubber.amp, sp->rubber.z,
                            sp->rubber.grid);
    }
    sp->pw.cam_yaw = sp->cam.yaw;
    player_update(&sp->pl, obj, &sp->pw);
    draw_body(sp, obj, &sp->pl, 0);
}

/* PRG5P 0x060BF3D8: spawn a damped sine ripple on Rubber's bounce amplitude. */
static void rubber_spawn_ripple(struct stage_play *sp, uint16_t phase, int16_t amp)
{
    for (int i = 0; i < 2; i++) {
        if (!sp->rubber.ripple[i].active) {
            sp->rubber.ripple[i].active = 1;
            sp->rubber.ripple[i].amp = amp;
            sp->rubber.ripple[i].phase = phase;
            sp->rubber.ripple[i].step = 0x0400u;
            sp->rubber.ripple[i].decay = -3;
            return;
        }
    }
}

/* PRG5P 0x060BF244..0x060BF524: Rubber's floor-dent amplitude controller. */
static void rubber_floor_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play *sp = user;
    struct obj_node *pl = sp->pl_obj;
    int32_t px = pl->b.x;
    int32_t pz = pl->b.z;

    /* Walk the flat-zone rectangle table at 0x060BF5DC in PRG5P.BIN. */
    int32_t cap = 0x0100;
    uint32_t off = 0x060BF5DCu - PRG_OVERLAY_BASE;
    while (sp->prg && off + 4u <= sp->prg_size) {
        int32_t x0 = (int32_t)be32(sp->prg + off);
        if (x0 == -1) {
            break;
        }
        if (off + 16u > sp->prg_size) {
            break;
        }
        int32_t z0 = (int32_t)be32(sp->prg + off + 4);
        int32_t x1 = (int32_t)be32(sp->prg + off + 8);
        int32_t z1 = (int32_t)be32(sp->prg + off + 12);
        off += 16u;
        if (px > x0 && x1 > px && pz > z0 && z1 > pz) {
            int32_t ix0 = x0 + 0x00800000;
            int32_t iz0 = z0 + 0x00800000;
            int32_t ix1 = x1 - 0x00800000;
            int32_t iz1 = z1 - 0x00800000;
            if (px > ix0 && ix1 > px && pz > iz0 && iz1 > pz) {
                cap = 0;
            } else {
                int32_t d = x1 - px;
                int32_t dz1 = z1 - pz;
                int32_t dx0 = px - x0;
                int32_t dz0 = pz - z0;
                if (dz1 <= d) d = dz1;
                if (dx0 <= d) d = dx0;
                if (dz0 <= d) d = dz0;
                cap = 0x0100 - (int32_t)(((uint32_t)d >> 16) << 1);
            }
            break;
        }
    }
    sp->rubber.cap = cap;

    int is_child = (pl->b.work0[6] != 0);
    int on_ground = (sp->pl.action == 0);
    int32_t amp = 0;

    switch (sp->rubber.state) {
    case 0: /* 0x060BF348: idle */
        if (is_child) {
            if (!on_ground) {
                sp->rubber.timer = 15;
                sp->rubber.state = 1;
                sp->rubber.val = cap;
                amp = cap;
            } else {
                amp = cap;
            }
        } else {
            int32_t fl, cl;
            ground_height(&sp->ground, px, pz, pl->b.y, &fl, &cl);
            int32_t dc = cl - pl->b.y;
            int32_t df = pl->b.y - fl;
            if (dc > df) {
                sp->rubber.grid = 1;
                int32_t a = 0x0180 - (int32_t)(((uint32_t)df >> 16) << 1);
                if (a <= 0) {
                    amp = 0;
                } else if (a > cap) {
                    amp = -cap;
                } else {
                    amp = -a;
                }
            } else {
                sp->rubber.grid = 0;
                int32_t a = 0x0180 - (int32_t)(((uint32_t)dc >> 16) << 1);
                amp = (a > 0) ? a : 0;
            }
        }
        break;
    case 1: /* 0x060BF424: leave wait */
        sp->rubber.timer--;
        if (sp->rubber.timer == 0) {
            sp->rubber.state = 2;
            amp = sp->rubber.val;
            rubber_spawn_ripple(sp, 0x8000u, (int16_t)amp);
            break;
        }
        /* fall through - air decay, 0x060BF446 */
    case 2: /* 0x060BF446: air decay */
        if (!is_child) {
            sp->rubber.state = 0;
            amp = cap;
        } else if (on_ground) {
            sp->rubber.state = 4;
            amp = sp->rubber.val;
        } else {
            int32_t v = sp->rubber.val - 8;
            if (v <= 0) {
                sp->rubber.state = 3;
                v = 0;
            }
            sp->rubber.val = v;
            amp = v;
        }
        break;
    case 3: /* 0x060BF4A4: air zero */
        if (!is_child) {
            sp->rubber.state = 0;
            amp = cap;
        } else if (!on_ground) {
            amp = 0;
        } else {
            sp->rubber.state = 4;
            rubber_spawn_ripple(sp, 0x0000u, (int16_t)cap);
            amp = 0;
        }
        break;
    case 4: /* 0x060BF4D8: land rise */
        if (!is_child) {
            sp->rubber.state = 0;
            amp = cap;
        } else if (!on_ground) {
            sp->rubber.state = 1;
            amp = sp->rubber.val;
        } else {
            int32_t v = sp->rubber.val + 8;
            if (v >= 0x0100) {
                sp->rubber.state = 0;
                v = 0x0100;
            }
            sp->rubber.val = v;
            amp = v;
        }
        break;
    default:
        break;
    }

    if (amp > cap) {
        amp = cap;
    }
    sp->rubber.amp = (int16_t)amp;
    if (is_child) {
        sp->rubber.grid = 0;
    }
    sp->rubber.x = (int16_t)((uint32_t)px >> 16);
    sp->rubber.z = (int16_t)((uint32_t)pz >> 16);
}

/* PRG5P 0x060BF584: active floor ripples on obj_list_effect. */
static void rubber_ripple_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play *sp = user;
    for (int i = 0; i < 2; i++) {
        if (!sp->rubber.ripple[i].active) {
            continue;
        }
        sp->rubber.ripple[i].phase = (uint16_t)(sp->rubber.ripple[i].phase + sp->rubber.ripple[i].step);
        int32_t s, c;
        math_sincos((int16_t)sp->rubber.ripple[i].phase, &s, &c);
        int16_t a = (int16_t)(sp->rubber.ripple[i].amp + sp->rubber.ripple[i].decay);
        if (a <= 0) {
            sp->rubber.ripple[i].active = 0;
        } else {
            sp->rubber.ripple[i].amp = a;
            int32_t delta = math_mul_hi((int32_t)a << 16, s << 2);
            sp->rubber.amp = (int16_t)(sp->rubber.amp + delta);
        }
    }
}

/* func_0603D9B6 / func_0603E438 / func_0603E4D0: Ideya Palace roof clamp,
 * child-to-NiGHTS dualization trigger, and camera distance ease-out. */
/* D_0603BF0C: where NiGHTS waits in each dream's Ideya Palace. */
static const int16_t p2_pos[6][3] = {
    { 0x0FFF, 0x08CB, 0x0B40 }, { 0x14AB, 0x0A71, 0x069D }, { 0x1C05, 0x066B, 0x04C0 },
    { 0x0DB5, 0x02CE, 0x0DE0 }, { 0x1454, 0x0409, 0x0B00 }, { 0x1200, 0x1874, 0x07D5 },
};

/* The palace NiGHTS' reactions to the child (r12+40), by the child's squared
 * distance in whole units. Comments name each one's function. */
enum {
    P2_FAR,        /* func_06022390 */
    P2_LEAVING,    /* func_060223D4 */
    P2_NEAR,       /* func_06022444 */
    P2_NEARER,     /* func_060224B8 */
    P2_CLOSE,      /* func_06022508 */
    P2_CLOSEST,    /* func_06022548 */
    P2_DUALIZED,   /* func_06022564: the child has become NiGHTS */
};

static void p2_react(struct stage_play *sp, int32_t d2)
{
    struct player_state *ps = &sp->p2.ps;
    int odd = (sp->gs.tick_count & 1u) != 0u;
    int16_t look = odd ? 0x52 : 0x53;
    switch (sp->p2.wake) {
    case P2_FAR:
        if (d2 < 0x10000) {
            ps->anim.motion_req = odd ? 0x3A : 0x3B;
            ps->anim.morph_id = 0;
            sp->p2.wake = P2_NEAR;
            ps->anim.alt_next = look;
        }
        break;
    case P2_LEAVING:
        if (d2 >= 0x24000) {
            ps->anim.motion_req = 0x3C;
            ps->anim.morph_id = 7;
            sp->p2.wake = P2_FAR;
        } else if (d2 < 0x10000) {
            if (sp->dualized < 0) {
                ps->anim.motion_req = 0x40;
                sp->p2.wake = P2_DUALIZED;
            } else {
                ps->anim.motion_req = 0x55;
                sp->p2.wake = P2_NEAR;
                ps->anim.alt_next = look;
            }
        }
        break;
    case P2_NEAR:
        if (d2 >= 0x10000) {
            ps->anim.motion_req = 0x5D;
            ps->anim.alt_next = 0x45;
            sp->p2.wake = P2_LEAVING;
        } else if (d2 < 0x9000) {
            if (sp->dualized < 0) {
                ps->anim.alt_next = 0x40;
                sp->p2.wake = P2_DUALIZED;
            } else {
                ps->anim.motion_req = 0x43;
                sp->p2.wake = P2_NEARER;
                ps->anim.alt_next = look;
            }
        }
        break;
    case P2_NEARER:
        if (d2 >= 0x9000) {
            ps->anim.motion_req = 0x5D;
            ps->anim.alt_next = 0x5B;
            sp->p2.wake = P2_NEAR;
        } else if (d2 < 0x4000) {
            ps->anim.motion_req = look;
            sp->p2.wake = P2_CLOSE;
        }
        break;
    case P2_CLOSE:
        if (d2 >= 0x4000) {
            ps->anim.motion_req = 0x3F;
            ps->anim.alt_next = 0x59;
            sp->p2.wake = P2_NEARER;
        } else if (d2 < 0x1000) {
            ps->anim.motion_req = 0x57;
            sp->p2.wake = P2_CLOSEST;
        }
        break;
    case P2_CLOSEST:
        if (d2 >= 0x1000) {
            ps->anim.motion_req = 0x42;
            sp->p2.wake = P2_CLOSE;
        }
        break;
    case P2_DUALIZED:
        if (d2 < 0x10000) {
            sp->p2.wake = P2_LEAVING;
        } else if (sp->pl.anim.motion_req == 0xAE) {
            ps->anim.motion_req = 0x44;
        }
        break;
    }
}

/* func_06022EE8: the palace NiGHTS' animation step, then its draw. */
static void p2_animate_and_draw(struct stage_play *sp)
{
    struct obj_node *o = sp->p2.obj;
    uint16_t word6 = (uint16_t)(o->b.work0[6] << 8 | o->b.work0[7]);
    anim_step(&sp->p2.ps.anim, sp->pw.anim_dir, sp->pw.plmot, sp->pw.plmot_size,
              &o->b.rot_x, o->b.rot_z, word6);
    draw_body(sp, o, &sp->p2.ps, 1);
}

/* NiGHTS in the Ideya Palace: player-type code with its own work blocks,
 * spawned by the palace when the child comes near. While the child is the
 * child it turns to watch it and wakes up as it comes closer. */
static void p2_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct player_state *ps = &sp->p2.ps;
    const struct obj_node *pl = sp->pl_obj;

    if (sp->p2.step == 0) {
        /* func_060221B0: waits for a draw tick */
        if (sp->gs.draw_pass == 0) {
            return;
        }
        player_reset(ps, obj);
        obj->b.work0[6] = 0x00;
        obj->b.work0[7] = 0x01;
        obj->b.gouraud = 0x190E;
        ps->anim.morph_id = 7;
        ps->anim.motion_req = 54;
        ps->anim.motion_cur = 54;
        ps->anim.blend_timer = 0;
        ps->anim.frame = 0;
        sp->p2.step = 1;
        obj->handler_id = 0x06022208u;
        p2_animate_and_draw(sp);
        return;
    }
    if (sp->p2.step == 1) {
        /* func_06022208, as motion 0x36 starts it: to its place in the palace */
        const int16_t *pos = p2_pos[(sp->gs.stage >> 1) % 6u];
        obj->b.x = (int32_t)pos[0] << 16;
        obj->b.y = (int32_t)pos[1] << 16;
        obj->b.z = (int32_t)pos[2] << 16;
        obj->b.rot_x = obj->b.rot_y = obj->b.rot_z = 0;
        sp->p2.wake = P2_FAR;
        obj->b.work0[0] = 1;
        obj->b.draw_flags |= OBJ_DRAW_HIDDEN;
        sp->p2.step = 2;
        obj->handler_id = 0x060222A0u;
    }

    /* .L060222A0 */
    if ((pl->b.work0[7] & 0x70u) == 0u) {
        return;   /* the player is NiGHTS */
    }
    /* Lights its colours only one tick in 17. */
    if (--obj->b.work0[0] == 0) {
        obj->b.work0[0] = 16;
        obj->b.draw_flags ^= OBJ_DRAW_HIDDEN;
        if (!(obj->b.draw_flags & OBJ_DRAW_HIDDEN)) {
            obj->b.work0[0] = 1;
        }
    }
    int32_t dx = pl->b.x - obj->b.x, dz = pl->b.z - obj->b.z;
    int32_t d2 = math_mul_hi(dx, dx) + math_mul_hi(dz, dz);
    if (d2 >= 0x27100) {
        player_common(ps, obj, &sp->pw);
        return;
    }
    obj->b.rot_x = math_atan2(dx, dz);
    p2_react(sp, d2);
    player_common(ps, obj, &sp->pw);
    p2_animate_and_draw(sp);
}

/* obj_find_near_player for one player: the 3D distance against range. */
static int near_player(const struct obj_node *pl, int32_t x, int32_t y, int32_t z, int32_t range)
{
    int32_t dx = pl->b.x - x, dy = pl->b.y - y, dz = pl->b.z - z;
    return math_mul_hi(dx, dx) + math_mul_hi(dy, dy) + math_mul_hi(dz, dz) < math_mul_hi(range, range);
}

/* func_06017440: squared distance (whole units) under limit. */
static int near_2d(int32_t dx, int32_t dz, int32_t limit)
{
    int32_t d2 = math_mul_hi(dx, dx);
    return d2 < limit && d2 + math_mul_hi(dz, dz) < limit;
}

static void palace_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play *sp = user;
    if ((sp->gs.stage & 1u) != 0u || (sp->gs.stage >> 1) >= 6u) {
        return;
    }
    unsigned si = sp->gs.stage >> 1;
    int32_t px = palace_pose[si].x;
    int32_t py = palace_pose[si].y;
    int32_t pz = palace_pose[si].z;
    struct obj_node *pl = sp->pl_obj;

    /* func_0603D9E8: NiGHTS appears in the palace as the child comes near,
     * and the Nightmaren manager is told. */
    if (!sp->p2_spawned && near_player(pl, px, py, pz, 0x01000000)) {
        sp->p2_spawned = 1;
        sp->nightmaren.mgr_mask = 1;
        sp->nightmaren.mgr_cmd = 2;
        int failed = 0;
        struct obj_node *n = obj_alloc(&sp->gs.objs, OBJ_LIST_MANAGER, &failed);
        if (n) {
            n->handler = p2_handler;
            n->handler_id = 0x060221B0u;
            sp->p2.obj = n;
            sp->p2.step = 0;
        }
    }

    /* Keep player below palace roof when horizontally inside +-0x52. */
    int32_t ax = pl->b.x - px;
    if (ax < 0) ax = -ax;
    if (ax < 0x00520000) {
        int32_t az = pl->b.z - pz;
        if (az < 0) az = -az;
        if (az < 0x00520000) {
            int32_t roof = py + (int32_t)0xFFEA0000;
            if (pl->b.y >= roof) {
                pl->b.y = roof;
            }
        }
    }

    /* Dualization trigger (func_0603DC7A..func_0603DE18): child below palace->y,
     * within 2D squared distance 0x400 (func_06017440), within +-0xA0 in Y,
     * and not yet dualized. */
    if (sp->dualized == 0 && pl->b.y < py &&
        ((uint32_t)pl->b.work64 >> 24) == 0u &&
        pl->b.y >= py - 0x00A00000 && pl->b.y < py + 0x00A00000) {
        int32_t dx = px - pl->b.x;
        int32_t dz = pz - pl->b.z;
        int32_t d2x = math_mul_hi(dx, dx);
        int32_t d2z = math_mul_hi(dz, dz);
        if (d2x < 0x0400 && d2x + d2z < 0x0400) {
            sp->dualized = -1;
            if (pl->b.work0[6] != 0) {
                player_enter_flight(&sp->pl, pl, &sp->pw,
                                    palace_pose[si].course_pos,
                                    palace_pose[si].course,
                                    py + (int32_t)0xFFB00000);
                sfx_play(4, 1, 58);     /* 0x0603E486 */
                sp->cam.yaw_offset = 0;
                sp->cam_dist_ease = 1;
            }
            sp->gs.time_left = 0x1C20;
            /* func_0603E9D0(0): Nightmaren #0 stops following the player. */
            sp->nightmaren.mgr_mask |= 1u;
            sp->nightmaren.mgr_cmd = 1;
        }
    }

    /* Lit by the palace while within 64 units of it (0x0603DFEC). */
    if (near_2d(px - pl->b.x, pz - pl->b.z, 0x1000)) {
        light_request(&sp->light, 0, 6, 95);
    }
    if (sp->p2.obj && near_2d(px - sp->p2.obj->b.x, pz - sp->p2.obj->b.z, 0x1000)) {
        light_request(&sp->light, 1, 6, 95);
    }

    /* func_0603E4D0: appended to obj_list_stage, so it runs on the same tick
     * dualization spawns it and eases camera distance up to 0x100. */
    if (sp->cam_dist_ease) {
        int16_t d = (int16_t)(sp->cam.dist + 2);
        if (d >= 0x0100) {
            sp->cam.dist = 0x0100;
            sp->cam_dist_ease = 0;
        } else {
            sp->cam.dist = d;
        }
    }
}

/* func_06017F80 (the trail manager): its one effect on the player. */
static void trail_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play *sp = user;
    if (sp->pl_obj->b.work0[6] != 0) {
        sp->pl.dash_timer = 0;
    }
    /* The player's light flashes while it dashes. */
    if (sp->gs.freeze == 0 && sp->pl.dash_timer != 0) {
        light_request(&sp->light, 0, 1, 100);
    }
}

/* The dream's opening: func_060324F8, then func_06032874 for the even
 * stages: the child drops in while the camera pulls in, then input opens. */
static void opening_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play *sp = user;
    struct cam_state *cam = &sp->cam;
    switch (sp->opening_state) {
    case 0:
        sfx_stop(2);    /* 0x06032520: func_060324F8, as it sets the opening up */
        sp->pl_obj->b.rot_y = (int16_t)opening_view[(sp->gs.stage >> 1) & 7u][0];
        cam->yaw_offset = (int16_t)opening_view[(sp->gs.stage >> 1) & 7u][1];
        sp->opening_state = 1;
        return;
    case 1:
        cam->lead_yaw = 0;
        cam->yaw_offset = (int16_t)((uint16_t)cam->yaw_offset & 0xC000u);
        cam->yaw_speed = 0x1000;
        sp->opening_timer = 0x80;
        sp->opening_state = 2;
        /* fall through */
    case 2: {
        light_request(&sp->light, 0, 13, 90);   /* .L060328A2 */
        int16_t t = (int16_t)(sp->opening_timer - 1);
        if (t > 0) {
            sp->opening_timer = t;
            cam->flags |= 1u;
            int16_t d = (int16_t)(cam->dist + 1);
            cam->dist = (d >= 0x00C0) ? 0x00C0 : d;
            cam->lead_yaw = (int16_t)(cam->lead_yaw - 0x0200);
            sp->pl_obj->b.vy = 0x00040000;
            return;
        }
        cam->dist = 0x00C0;
        cam->lead_yaw = 0;
        cam->yaw_speed = 0x0200;
        sp->opening_timer = 0x20;
        sp->pl.flags &= (uint8_t)~PLAYER_INPUT_LOCK;
        sp->opening_state = 3;
        return;
    }
    case 3: {
        /* func_06032960: after 32 ticks, the Ideya come out. */
        light_request(&sp->light, 0, 13, 90);
        int16_t t = (int16_t)(sp->opening_timer - 1);
        if (t > 0) {
            sp->opening_timer = t;
            return;
        }
        for (int k = 0; k < 4; k++) {
            sp->ideya[k].phase = 1;
        }
        sp->opening_state = 4;
        return;
    }
    case 4: {
        /* func_060329D6: once the last Ideya flies off, fix the camera on
         * Nightmaren #1 from D_06033928 and lock player input. */
        light_request(&sp->light, 0, 13, 90);
        if (sp->opening_signal == 0) {
            return;
        }
        cam->ctrl_flags |= 4u;
        cam->mode = 1;
        uint32_t idx = (uint32_t)(sp->gs.stage >> 1);
        if (idx < 6u) {
            cam->fixed_x = (int32_t)opening_cam_pos[idx][0] << 16;
            cam->fixed_y = (int32_t)opening_cam_pos[idx][1] << 16;
            cam->fixed_z = (int32_t)opening_cam_pos[idx][2] << 16;
        }
        sp->pl.flags |= PLAYER_INPUT_LOCK;
        sp->opening_state = 5;
        return;
    }
    case 5:
        /* func_06032A70: wait until Ideya #3 finishes the cutscene. */
        if (sp->opening_signal != -2) {
            return;
        }
        cam->ctrl_flags &= ~12u;
        cam->mode = 0;
        cam->track_y = sp->pl_obj->b.y;
        cam->flags &= (uint16_t)~1u;
        sp->opening_done = 1;
        sp->opening_state = 6;
        return;
    default:
        return;
    }
}

/* Reads Ideya Capture #0 position for stage from D_0603EB54 in 0NIGHTS. */
static void capture0_pos(const struct stage_play *sp,
                         int32_t *out_x, int32_t *out_y, int32_t *out_z)
{
    uint32_t tbl_off = 0x0603EB54u - 0x06004000u + (uint32_t)(sp->gs.stage >> 1) * 4u;
    uint32_t list_addr = be32(sp->nights + tbl_off);
    uint32_t rec_addr = be32(sp->nights + (list_addr - 0x06004000u));
    const uint8_t *rec = sp->nights + (rec_addr - 0x06004000u);
    int32_t w0 = (int32_t)be32(rec);
    int32_t w1 = (int32_t)be32(rec + 4);
    if (w0 >= 0) {
        struct path_sample s;
        path_eval(&sp->path, (int8_t)(w0 & 0xFF), w0, &s);
        *out_x = s.x;
        *out_z = s.z;
    } else {
        *out_x = 0x1F300000;
        *out_z = 0x10F00000;
    }
    *out_y = (w1 >= 0) ? w1 : -w1;
}

struct orbit {
    uint16_t *ang0, *ang1, *ang2;   /* obj+64..68 */
    int32_t *x, *y, *z;
};

/* func_06034956: a Nightmaren bobbing around (cx, cy, cz) at radius r_int. */
static void orbit_step(const struct orbit *o, int32_t r_int, int32_t cx, int32_t cy, int32_t cz)
{
    int16_t a2 = (int16_t)(*o->ang2 + 64u);
    *o->ang2 = (uint16_t)a2;
    int32_t lim = 0x4000;
    int32_t v = a2;
    if (v > lim) {
        v = (lim << 1) - v;
        lim = -lim;
    }
    if (v <= lim) {
        v = (lim << 1) - v;
    }
    int32_t s, c;
    math_sincos((int16_t)v, &s, &c);
    int16_t delta = (int16_t)((uint32_t)s >> 4);
    uint16_t a0 = (uint16_t)(*o->ang0 + (uint16_t)delta + 32u);
    *o->ang0 = a0;
    math_sincos((int16_t)a0, &s, &c);
    int32_t sx = (int32_t)((uint32_t)s << 2);
    int32_t cx_t = (int32_t)((uint32_t)c << 2);
    *o->x = cx + (int32_t)((int64_t)sx * (int64_t)r_int);
    *o->z = cz + (int32_t)((int64_t)cx_t * (int64_t)r_int);

    uint16_t a1 = (uint16_t)(*o->ang1 + 0x0400u);
    *o->ang1 = a1;
    math_sincos((int16_t)a1, &s, &c);
    int32_t sy = (int32_t)((uint32_t)s << 2);
    *o->y = cy + (int32_t)((int64_t)sy * (int64_t)r_int);
}

static void nightmaren_orbit(struct stage_play *sp, int32_t r_int,
                             int32_t cx, int32_t cy, int32_t cz)
{
    struct orbit o = { &sp->nightmaren.ang0, &sp->nightmaren.ang1, &sp->nightmaren.ang2,
                       &sp->nightmaren.x, &sp->nightmaren.y, &sp->nightmaren.z };
    orbit_step(&o, r_int, cx, cy, cz);
}

/* func_060349D0: the unit vector along d (16.16), and |d| in whole units.
 * At |d| = 0 the divider overflows, as the game's does. */
static uint32_t unit_vector(int32_t dx, int32_t dy, int32_t dz, int32_t out[3])
{
    int64_t sum = (int64_t)dx * dx + (int64_t)dy * dy + (int64_t)dz * dz;
    uint32_t dist = math_sqrt((uint32_t)((uint64_t)sum >> 32));
    int32_t dvsr = (int32_t)(dist << 16);
    out[0] = math_div64((int16_t)((uint32_t)dx >> 16), (uint32_t)dx << 16, dvsr);
    out[1] = math_div64((int16_t)((uint32_t)dy >> 16), (uint32_t)dy << 16, dvsr);
    out[2] = math_div64((int16_t)((uint32_t)dz >> 16), (uint32_t)dz << 16, dvsr);
    return dist;
}

/* func_060349D0 + func_0603489C: compute velocity toward target and step once. */
static void nightmaren_launch(struct stage_play *sp)
{
    int32_t u[3];
    uint32_t dist = unit_vector(sp->nightmaren.target_x - sp->nightmaren.x,
                                sp->nightmaren.target_y - sp->nightmaren.y,
                                sp->nightmaren.target_z - sp->nightmaren.z, u);
    int32_t spd = (int32_t)((uint16_t)sp->nightmaren.speed_w >> 8);
    sp->nightmaren.vx = spd * u[0];
    sp->nightmaren.vy = spd * u[1];
    sp->nightmaren.vz = spd * u[2];
    sp->nightmaren.dist_rem = (int32_t)dist - spd;
    sp->nightmaren.x += sp->nightmaren.vx;
    sp->nightmaren.y += sp->nightmaren.vy;
    sp->nightmaren.z += sp->nightmaren.vz;
}

/* func_060344F0 for Nightmaren #0, as far as the light: commanded to follow
 * the player (state 2, func_060345FA) it bobs around it on a widening orbit
 * and points GBR_LIGHT2_DIR from itself to the player (func_06034804). Its
 * other states only move it, which nothing ported looks at. */
static void nightmaren0_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play *sp = user;
    if (sp->nightmaren.mgr_mask & 1u) {
        sp->nightmaren.mgr_mask ^= 1u;
        sp->nm0.state = (uint8_t)sp->nightmaren.mgr_cmd;
    }
    if (sp->nm0.state == 0) {        /* func_060347F0 */
        sp->nm0.orbit_r &= 0x0000FFFF;
        return;
    }
    if (sp->nm0.state != 2) {
        return;
    }
    int32_t r = sp->nm0.orbit_r;
    if (r > 0x00200000) {
        r -= 0x4000;
    } else if (r < 0x00200000) {
        r += 0x4000;
    }
    sp->nm0.orbit_r = r;
    const struct obj_node *pl = sp->pl_obj;
    struct orbit o = { &sp->nm0.ang0, &sp->nm0.ang1, &sp->nm0.ang2,
                       &sp->nm0.x, &sp->nm0.y, &sp->nm0.z };
    orbit_step(&o, (int32_t)((uint32_t)r >> 16), pl->b.x, pl->b.y, pl->b.z);
    unit_vector(pl->b.x - sp->nm0.x, pl->b.y - sp->nm0.y, pl->b.z - sp->nm0.z, sp->light2_dir);
}

/* func_060344F0: Nightmaren #1 (D_060F30B0), which the camera watches. */
static void nightmaren_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play *sp = user;
    if (sp->nightmaren.mgr_mask & 2u) {
        sp->nightmaren.mgr_mask ^= 2u;
        sp->nightmaren.state = sp->nightmaren.mgr_cmd;
    }
    switch (sp->nightmaren.state) {
    case 0: /* func_060347F0 */
        sp->nightmaren.speed_w = 0x0500;
        sp->nightmaren.orbit_r &= 0x0000FFFF;
        return;
    case 9: /* func_06034660: orbit the Ideya */
        if (sp->opening_done != 0) {
            return;
        }
        sp->nightmaren.speed_w = 0x0500;
        {
            int16_t cap = (sp->gs.game_mode == 0) ? 0x0080 : 0x0100;
            int16_t rx = (int16_t)(sp->nightmaren.rot_x + 2);
            sp->nightmaren.rot_x = (rx >= cap) ? cap : rx;
        }
        if (sp->nightmaren.orbit_r > 0x00030000) {
            sp->nightmaren.orbit_r -= 0x4000;
        } else if (sp->nightmaren.orbit_r < 0x00030000) {
            sp->nightmaren.orbit_r += 0x4000;
        }
        nightmaren_orbit(sp, (int32_t)((uint32_t)sp->nightmaren.orbit_r >> 16),
                         sp->nightmaren.target_x, sp->nightmaren.target_y,
                         sp->nightmaren.target_z);
        return;
    case 7: /* func_060347C2 -> func_06034862 */
        {
            int16_t sw = (int16_t)(sp->nightmaren.speed_w + 16);
            sp->nightmaren.speed_w = (sw > 0x2000) ? 0x2000 : sw;
            int16_t cap = (sp->gs.game_mode == 0) ? 0x0080 : 0x0100;
            int16_t rx = (int16_t)(sp->nightmaren.rot_x + 2);
            sp->nightmaren.rot_x = (rx >= cap) ? cap : rx;
            sp->nightmaren.orbit_r &= 0x0000FFFF;
            nightmaren_launch(sp);
            sp->nightmaren.state = 8;
        }
        return;
    case 8: /* func_060347E0 -> func_060348E2 */
        {
            int16_t sw = (int16_t)(sp->nightmaren.speed_w + 16);
            sp->nightmaren.speed_w = (sw > 0x2000) ? 0x2000 : sw;
            int16_t cap = (sp->gs.game_mode == 0) ? 0x0080 : 0x0100;
            int16_t rx = (int16_t)(sp->nightmaren.rot_x + 2);
            sp->nightmaren.rot_x = (rx >= cap) ? cap : rx;
            sp->nightmaren.orbit_r &= 0x0000FFFF;
            sp->nightmaren.x += sp->nightmaren.vx;
            sp->nightmaren.y += sp->nightmaren.vy;
            sp->nightmaren.z += sp->nightmaren.vz;
            int32_t rem = sp->nightmaren.dist_rem - 6;
            if (rem > 0) {
                sp->nightmaren.dist_rem = rem;
            } else {
                sp->nightmaren.x = sp->nightmaren.target_x;
                sp->nightmaren.y = sp->nightmaren.target_y;
                sp->nightmaren.z = sp->nightmaren.target_z;
                sp->nightmaren.state = 9;
            }
        }
        return;
    default:
        return;
    }
}

/* func_060333A8: position an Ideya at radius around the player, clamped to ground. */
static void ideya_place_around_player(struct stage_play *sp, int k)
{
    int32_t s, c;
    math_sincos_fx(sp->ideya[k].angle, &s, &c);
    int32_t x = sp->pl_obj->b.x + math_fxmul(sp->ideya[k].radius, c);
    int32_t z = sp->pl_obj->b.z + math_fxmul(sp->ideya[k].radius, s);
    sp->ideya[k].x = x;
    sp->ideya[k].z = z;
    int32_t fl, cl;
    ground_height(&sp->ground, x, z, sp->ideya[k].y, &fl, &cl);
    fl += 0x00400000;
    cl -= 0x00400000;
    int32_t y = sp->pl_obj->b.y;
    if (y >= cl) {
        y = cl;
    }
    if (y < fl) {
        y = fl;
    }
    sp->ideya[k].y = y;
}

/* func_0603340C: advance Ideya #3 along its yaw and step y toward target. */
static void ideya_fly_step(struct stage_play *sp, int k)
{
    int32_t s, c;
    math_sincos_fx(sp->ideya[k].yaw, &s, &c);
    sp->ideya[k].x += math_fxmul(sp->ideya[k].speed, c);
    sp->ideya[k].z += math_fxmul(sp->ideya[k].speed, s);
    math_step_toward(&sp->ideya[k].y, sp->ideya[k].radius, 0x00040000);
    int32_t fl, cl;
    ground_height(&sp->ground, sp->ideya[k].x, sp->ideya[k].z, sp->ideya[k].y, &fl, &cl);
    fl += 0x00400000;
    cl -= 0x00400000;
    if (sp->ideya[k].y >= cl) {
        sp->ideya[k].y = cl;
    }
    if (sp->ideya[k].y < fl) {
        sp->ideya[k].y = fl;
    }
}

/* func_0603384C: tell Nightmaren #1 to orbit Ideya #3's current position. */
static void ideya3_tell_nightmaren(struct stage_play *sp)
{
    sp->nightmaren.mgr_mask |= 2u;
    sp->nightmaren.mgr_cmd = 9;
    sp->nightmaren.target_x = sp->ideya[3].x;
    sp->nightmaren.target_y = sp->ideya[3].y;
    sp->nightmaren.target_z = sp->ideya[3].z;
}

/* D_060338F0: how long each Ideya waits before flying at the child. */
static const int16_t ideya_delay[4] = { 0, 10, 20, 30 };

/* func_06033246 and on: each Ideya circles in to the child, knocks it back,
 * and flies off; Ideya #3 then leads Nightmaren #1 to Ideya Capture #0. */
static void ideya_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play *sp = user;
    for (int k = 0; k < 4; k++) {
        struct obj_node *pl = sp->pl_obj;
        switch (sp->ideya[k].phase) {
        case 1:     /* func_06033246 */
            sp->ideya[k].delay = ideya_delay[k];
            {
                uint32_t si = (uint32_t)(sp->gs.stage >> 1);
                uint16_t base = opening_view[si & 7u][1];
                sp->ideya[k].angle = (int16_t)(base + ideya_ang_ofs[si < 6u ? si : 0u][k]);
            }
            sp->ideya[k].radius = 0x01000000;
            sp->ideya[k].speed = 0x00040000;
            sp->ideya[k].phase = 2;
            break;
        case 2: {   /* func_060332C8 */
            int16_t d = (int16_t)(sp->ideya[k].delay - 1);
            if (d >= 0) {
                sp->ideya[k].delay = d;
            } else {
                sp->ideya[k].phase = 3;
            }
            break;
        }
        case 3: {   /* func_060332E4: closing in */
            int32_t v = sp->ideya[k].speed + 0x2000;
            if (v >= 0x00040000) {
                v = 0x00040000;
            }
            sp->ideya[k].speed = v;
            int32_t r = sp->ideya[k].radius - v;
            if (r >= 0) {
                sp->ideya[k].radius = r;
                if (k == 3) {
                    ideya_place_around_player(sp, 3);
                }
                break;
            }
            sp->ideya[k].speed = -v;
            if (k == 0) {
                sfx_play(1, 2, 1);      /* 0x06033370: the first Ideya's object only */
            }
            sp->pl.anim.motion_req = 0xAE;
            sp->pl.anim.motion_cur = 0;
            sp->pl.motion_wait = 0x9E;
            sp->pl.flags = PLAYER_INPUT_LOCK;
            sp->pl.held = 0;
            sp->pl.trig = 0;
            sp->pl.action = -127;
            sp->pl.thrust = 0;
            pl->b.vy = (int32_t)0xFFFC0000;
            sp->ideya[k].phase = 4;
            break;
        }
        case 4: {   /* func_0603347C: flying off */
            int32_t v = sp->ideya[k].speed + 0x2000;
            if (v >= 0x00080000) {
                v = 0x00080000;
            }
            sp->ideya[k].speed = v;
            int32_t r = sp->ideya[k].radius - v;
            if (r >= (int32_t)0xFF000000) {
                sp->ideya[k].radius = r;
                if (k == 3) {
                    ideya3_tell_nightmaren(sp);
                    ideya_place_around_player(sp, 3);
                }
                break;
            }
            if (k == 3) {
                sp->opening_signal = -1;
                int32_t cx, cy, cz;
                capture0_pos(sp, &cx, &cy, &cz);
                int16_t a = math_atan2(sp->ideya[3].x - cx, sp->ideya[3].z - cz);
                int32_t s, c;
                math_sincos(a, &s, &c);
                sp->ideya[3].x = cx + (int32_t)((uint32_t)c << 12);
                sp->ideya[3].z = cz + (int32_t)((uint32_t)s << 12);
                sp->ideya[3].phase = 5;
            } else {
                sp->ideya[k].phase = 7;
            }
            break;
        }
        case 5: {   /* func_06033598: Ideya #3 flying to Ideya Capture #0 */
            int32_t cx, cy, cz;
            capture0_pos(sp, &cx, &cy, &cz);
            sp->ideya[3].radius = cy;
            sp->ideya[3].yaw = math_atan2(cx - sp->ideya[3].x, cz - sp->ideya[3].z);
            int32_t dx = sp->ideya[3].x - cx;
            int32_t dz = sp->ideya[3].z - cz;
            int32_t d2x = (int32_t)(((int64_t)dx * dx) >> 32);
            int32_t d2z = (int32_t)(((int64_t)dz * dz) >> 32);
            if (d2x < 0x4000 && (d2x + d2z) < 0x4000) {
                /* func_0603362C spawns Ideya Capture #0 (func_0603EF88), which
                 * runs later on this same tick and sets its Y from ground_height
                 * minus 0x300000, then directs Nightmaren #1 to cap_y - 0x500000. */
                int32_t fl, cl;
                int32_t probe_y = (cy < 0) ? -cy : cy;
                ground_height(&sp->ground, cx, cz, probe_y, &fl, &cl);
                int32_t cap_y = cl - 0x00300000;
                sp->ideya[3].delay = 127;
                sp->nightmaren.mgr_mask = 2u;
                sp->nightmaren.mgr_cmd = 7;
                sp->nightmaren.target_x = cx;
                sp->nightmaren.target_y = cap_y - 0x00500000;
                sp->nightmaren.target_z = cz;
                sp->ideya[3].radius = cy - 0x00800000;
                sp->ideya[3].phase = 6;
            } else {
                ideya3_tell_nightmaren(sp);
            }
            ideya_fly_step(sp, 3);
            break;
        }
        case 6: {   /* func_060337B8: waiting 127 ticks at the Capture */
            int16_t d = (int16_t)(sp->ideya[3].delay - 1);
            if (d >= 0) {
                sp->ideya[3].delay = d;
                if (d == 40) {
                    sp->pl.anim.motion_req = 0xAE;
                    sp->pl.anim.motion_cur = 0;
                    sp->pl.motion_wait = 0x9E;
                    sp->pl.held = 0;
                    sp->pl.trig = 0;
                    sp->pl.action = -127;
                    sp->pl.thrust = 0;
                    pl->b.vy = (int32_t)0xFFFC0000;
                }
                ideya_fly_step(sp, 3);
            } else {
                sp->opening_signal = -2;
                sp->ideya[3].phase = 7;
            }
            break;
        }
        default:
            break;
        }
    }
}

void stage_demo_init(struct stage_play *sp, const struct stage_files *f,
                     uint8_t stage, int loading_frames)
{
    memset(sp, 0, sizeof(*sp));
    struct game_state *gs = &sp->gs;
    game_init(gs);
    gs->stage = stage;
    gs->user = sp;
    game_demo_start(gs, f->demo, f->demo_size, (stage & 1) ? 0x0708 : 0x0E10);

    sp->nights = f->nights;
    sp->nights_size = f->nights_size;
    sp->prg = f->prg;
    sp->prg_size = f->prg_size;
    sp->nightmaren.ang0 = 0x4000u;
    sp->nightmaren.ang1 = 0x4000u;
    sp->nightmaren.ang2 = 0x4000u;
    sp->path.prg_buf = f->prg;
    sp->path.prg_size = f->prg_size;
    sp->path.prg_base = PRG_OVERLAY_BASE;
    sp->path.course_list_addr = path_stage_course_addr(stage);
    sp->ground.grd = f->grd_mut ? f->grd_mut : f->grd;
    sp->ground.grd_size = f->grd_size;
    if (stage == 2) {        /* Snow's overhangs */
        sp->ground.rd_hdr = f->rd_hdr;
        sp->ground.rd_hdr_size = f->rd_hdr_size;
    }
    sp->ground.stage = stage;
    gmem_add(&sp->mem, MORPH_RAM_BASE, sp->morph.ram, sizeof sp->morph.ram);
    gmem_add(&sp->mem, 0x06004000u, f->nights, f->nights_size);
    gmem_add(&sp->mem, 0x06080000u, f->pcomh, f->pcomh_size);
    gmem_add(&sp->mem, 0x06098000u, f->rd_hdr, f->rd_hdr_size);
    gmem_add(&sp->mem, PRG_OVERLAY_BASE, f->prg, f->prg_size);
    gmem_add(&sp->mem, 0x00280000u, f->pltex, f->pltex_size);
    gmem_add(&sp->mem, 0x00200000u, f->grd, f->grd_size);
    sp->pw.mem = &sp->mem;
    {
        unsigned v = (stage >> 1) % 6u;
        sp->far_clip = (int32_t)stage_view[v].far_clip << 16;
        sp->fog_near = stage_view[v].fog_near;
        sp->fog_scale = stage_view[v].fog_scale;
        sp->fog_r = stage_view[v].r;
        sp->fog_g = stage_view[v].g;
        sp->fog_b = stage_view[v].b;
    }
    sp->pw.morph = &sp->morph;
    /* tex_init_tables ran at boot, while the fade colour was still black. */
    tex_boot(&sp->tex, f->vdp1_vram, &sp->mem, 0);
    sp->pw.tex = &sp->tex;
    if (stage == 8 && f->grd_mut && f->grd_size >= 8u) {
        sp->land.grd = f->grd_mut;
        sp->land.grd_size = f->grd_size;
        for (int g = 0; g < 2; g++) {
            uint32_t gaddr = be32(f->grd_mut + g * 4);
            if (gaddr >= 0x00200000u && gaddr - 0x00200000u + 4u <= f->grd_size) {
                const uint8_t *gp = f->grd_mut + (gaddr - 0x00200000u);
                sp->land.grid[g].cols = be16(gp);
                sp->land.grid[g].rows = be16(gp + 2);
                sp->land.grid[g].cells = gp + 4;
            }
        }
        terrain_init(&sp->terrain, stage, 0, 0, 757);
    }
    if ((stage & 1u) == 0u && (stage >> 1) < 6u && f->nights &&
        f->nights_size >= (0x0603D910u - 0x06004000u) + 14u) {
        unsigned si = stage >> 1;
        sp->ground.solids[0].x = palace_pose[si].x;
        sp->ground.solids[0].y = palace_pose[si].y;
        sp->ground.solids[0].z = palace_pose[si].z;
        sp->ground.solids[0].rot_y = palace_pose[si].rot_y;
        sp->ground.solids[0].boxes = f->nights + (0x0603D910u - 0x06004000u);
        sp->ground.n_solids = 1;
    }

    sp->pw.gs = gs;
    sp->pw.path = &sp->path;
    sp->pw.ground = &sp->ground;
    sp->pw.anim_dir = f->nights + (0x06029ED4u - 0x06004000u);
    sp->pw.plmot = f->plmot;
    sp->pw.plmot_size = f->plmot_size;
    sp->pw.nights = f->nights;
    sp->pw.nights_size = f->nights_size;
    sp->dash_stock = 40;
    sp->pw.dash_stock = &sp->dash_stock;
    sp->cw.ground = &sp->ground;
    sp->cw.nights = f->nights;
    sp->cw.nights_size = f->nights_size;
    sp->cw.stage = stage;
    sp->cw.demo_mode = 1;
    sp->cw.debug_flags = gs->debug_flags;

    mtx_init(&sp->ms);
    mtx_push_identity(&sp->ms);

    /* func_0602E51E: the camera on the core list, the player on the
     * manager list, each set up by its first handler call. */
    int failed = 0;
    sp->cam_obj = obj_alloc(&gs->objs, OBJ_LIST_CORE, &failed);
    sp->pl_obj = obj_alloc(&gs->objs, OBJ_LIST_MANAGER, &failed);
    sp->pl_obj->b.x = 0x10000000;
    sp->pl_obj->b.y = 0x04000000;
    sp->pl_obj->b.z = 0x10000000;
    cam_init(&sp->cam, stage, 0);
    sp->cam_obj->handler = cam_handler;
    sp->cam_obj->handler_id = 0x06030344u;
    player_init(&sp->pl, sp->pl_obj, &sp->pw);
    sp->pl_obj->handler = player_handler;
    sp->pl_obj->handler_id = 0x060225E0u;

    /* The light manager, next on the manager list. Its first run lights
     * every slot with preset 14 at once (the loader's further runs change
     * nothing but spinning presets, which no slot shows yet). */
    struct obj_node *ln = obj_alloc(&gs->objs, OBJ_LIST_MANAGER, &failed);
    ln->handler = light_handler;
    ln->handler_id = 0x0604E2B8u;
    light_boot(&sp->light, &sp->mem);
    light_start(&sp->light);
    light_tick(&sp->light, gs->debug_flags, sp->light2_dir);
    ln = obj_alloc(&gs->objs, OBJ_LIST_MANAGER, &failed);
    ln->handler = stage_lights_handler;
    ln->handler_id = 0x060B0000u;   /* in the stage overlay */

    /* lbl_0602E6E4: the dream's time limit (the player's first face step,
     * above, read it as 0); back on the course's start, then the stage's start
     * point (0x0602C0F0), which moves the camera's tracked height too. */
    gs->time_left = TIME_LEFT_DREAM;
    sp->pl_obj->b.course = 0;
    sp->pl_obj->b.course_pos = 0;
    const int16_t *sp0 = start_pos[stage & 15u];
    int32_t old_y = sp->pl_obj->b.y;
    sp->pl_obj->b.x = (int32_t)sp0[0] << 16;
    sp->pl_obj->b.y = (int32_t)sp0[1] << 16;
    sp->cam.track_y += sp->pl_obj->b.y - old_y;
    sp->pl_obj->b.z = (int32_t)sp0[2] << 16;
    sp->pl_obj->b.course = (int8_t)sp0[3];
    sp->pl_obj->b.vy = 0;
    sp->pl.flags |= PLAYER_MOVE_LOCK;
    obj_move_to_list(&gs->objs, sp->pl_obj, OBJ_LIST_CORE);

    /* The loading screen's frames run the camera and player (VBlank-OUT,
     * func_06004F24, drawing). */
    gs->draw_pass = 1;
    for (int k = 0; k < loading_frames; k++) {
        cam_handler(&gs->objs, sp->cam_obj, sp);
        player_handler(&gs->objs, sp->pl_obj, sp);
        gs->tick_count++;
    }
    gs->draw_pass = 0;
    sp->cam.mode = 0;
    sp->pl.flags &= (uint8_t)~PLAYER_MOVE_LOCK;
    sp->pl_obj->b.vy = 0;
    gs->game_mode = GAME_MODE_PLAY;

    /* The stage's managers that touch the player and camera. */
    struct obj_node *n = obj_alloc(&gs->objs, OBJ_LIST_MANAGER, &failed);
    n->handler = nightmaren0_handler;
    n->handler_id = 0x060344F0u;
    n = obj_alloc(&gs->objs, OBJ_LIST_MANAGER, &failed);
    n->handler = nightmaren_handler;
    n->handler_id = 0x060344F0u;
    n = obj_alloc(&gs->objs, OBJ_LIST_MANAGER, &failed);
    n->handler = trail_handler;
    n->handler_id = 0x06017F80u;
    n = obj_alloc(&gs->objs, OBJ_LIST_MANAGER, &failed);
    n->handler = opening_handler;
    n->handler_id = 0x060324F8u;
    if (stage == 8) {
        n = obj_alloc(&gs->objs, OBJ_LIST_STAGE, &failed);
        n->handler = rubber_floor_handler;
        n->handler_id = 0x060BF244u;
        n = obj_alloc(&gs->objs, OBJ_LIST_EFFECT, &failed);
        n->handler = rubber_ripple_handler;
        n->handler_id = 0x060BF584u;
    }
    n = obj_alloc(&gs->objs, OBJ_LIST_STAGE, &failed);
    n->handler = palace_handler;
    n->handler_id = 0x0603D9B6u;
    n = obj_alloc(&gs->objs, OBJ_LIST_EFFECT, &failed);
    n->handler = ideya_handler;
    n->handler_id = 0x06033246u;
}

void stage_demo_tick(struct stage_play *sp)
{
    game_frame(&sp->gs);
    sp->gs.draw_pass ^= 1u;
}
