/* asm/game/0602E51C.s (stage loader), 06032444.s (the dream's opening),
 * 06017400.s (trail manager), 0602F104.s (game_frame). */
#include "stage.h"

#include <string.h>

#include "be.h"
#include "sfx.h"
#include "sprite.h"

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
    /* func_0602CB08: preset 8 while child waits with palace NiGHTS out
     * (play_state[9] == 0), or presets 9..12 once the mare's Capture breaks
     * (play_state[9] > 0, by play_state[3] mare index). */
    if (sp->dualized == 0 && sp->palace && sp->palace->b.anim_index != 0) {
        light_request(&sp->light, 0, 8, 90);
    } else if (sp->dualized > 0) {
        uint8_t mare = sp->mare;
        uint8_t preset = (mare < 3u) ? (uint8_t)(9u + mare) : 12u;
        light_request(&sp->light, 0, preset, 90);
    }
    uint8_t dream_preset = stage_light[(sp->gs.stage >> 1) % 6u];
    if (sp->gs.stage == 6 && sp->pl_obj->b.z < 0x0C280000) {
        /* PRG4P 0x060B0264: Ocean underwater/cave zone. */
        dream_preset = 26;
    } else if (sp->gs.stage == 8 && sp->pl_obj->b.x >= 0x10000000 &&
               (sp->pl_obj->b.z < 0x05380000 || sp->pl_obj->b.z >= 0x10300000)) {
        /* PRG5P 0x060B043A: Rubber indoor zone. */
        dream_preset = 27;
    }
    light_request(&sp->light, 0, dream_preset, 50);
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
        if (sp->rubber.timer - 1 == 0) {
            /* The game stores the count only when it is not 0, so it
             * stays 1. */
            sp->rubber.state = 2;
            amp = sp->rubber.val;
            rubber_spawn_ripple(sp, 0x8000u, (int16_t)amp);
            break;
        }
        sp->rubber.timer--;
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

    if (sp->p2.step == 3) {
        /* func_06022152: mare-clear celebration afterimage. */
        if (ps->anim.motion_req == 0x0036) {
            obj->b.work0[6] = 0x00;
            obj->b.work0[7] = 0x01;
            obj->b.work0[0] = 1;
            obj->b.draw_flags |= OBJ_DRAW_HIDDEN;
            sp->p2.step = 2;
            obj->handler_id = 0x060222A0u;
            return;
        }
        if (sp->pl.anim.motion_req == 0x005F && sp->pl.anim.blend_timer > 1u) {
            obj->b.x = pl->b.x;
            obj->b.y = pl->b.y;
            obj->b.z = pl->b.z;
            return;
        }
        p2_animate_and_draw(sp);
        return;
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

/* Resolve a Saturn HWRAM pointer in 0NIGHTS or PRG*P.BIN. */
static const uint8_t *stage_data(const struct stage_play *sp, uint32_t addr, uint32_t *available)
{
    if (addr >= 0x06004000u && sp->nights && addr - 0x06004000u < sp->nights_size) {
        uint32_t off = addr - 0x06004000u;
        *available = sp->nights_size - off;
        return sp->nights + off;
    }
    if (addr >= PRG_OVERLAY_BASE && sp->prg && addr - PRG_OVERLAY_BASE < sp->prg_size) {
        uint32_t off = addr - PRG_OVERLAY_BASE;
        *available = sp->prg_size - off;
        return sp->prg + off;
    }
    *available = 0;
    return NULL;
}

static const uint8_t *stage_mem(const struct stage_play *sp, uint32_t addr, uint32_t need)
{
    uint32_t available;
    const uint8_t *p = stage_data(sp, addr, &available);
    return need <= available ? p : NULL;
}

/* obj_find_near_player (0x060172DE): 3D sphere check against player_obj. */
static int stage_obj_near_player(const struct stage_play *sp,
                                 int32_t ox, int32_t oy, int32_t oz, int32_t rad)
{
    const struct obj_node *pl = sp->pl_obj;
    int32_t r2 = (int32_t)(((int64_t)rad * rad) >> 32);
    int32_t dx = pl->b.x - ox;
    int32_t d2 = (int32_t)(((int64_t)dx * dx) >> 32);
    if (d2 >= r2) return -1;
    int32_t dy = pl->b.y - oy;
    d2 += (int32_t)(((int64_t)dy * dy) >> 32);
    if (d2 >= r2) return -1;
    int32_t dz = pl->b.z - oz;
    d2 += (int32_t)(((int64_t)dz * dz) >> 32);
    if (d2 >= r2) return -1;
    return 0;
}

static int32_t fxmul(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * b) >> 16);
}

/* ---- Small helpers ---- */

static int16_t w0_s16(const struct obj_node *o, int off)
{
    return (int16_t)(((uint16_t)o->b.work0[off] << 8) | o->b.work0[off + 1]);
}

static void w0_set16(struct obj_node *o, int off, int16_t v)
{
    o->b.work0[off] = (uint8_t)((uint16_t)v >> 8);
    o->b.work0[off + 1] = (uint8_t)v;
}

/* (int64)a * a >> 32, as dmuls.l / sts mach. */
static int32_t sq_hi(int32_t a)
{
    return (int32_t)(((int64_t)a * a) >> 32);
}

/* func_06017960: 2D cross product (bz-pz)*(cx-px) - (bx-px)*(cz-pz). */
static int32_t solid_cross(int32_t px, int32_t pz, int32_t cx, int32_t cz,
                           int32_t bx, int32_t bz)
{
    int32_t a = fxmul(bx - px, cz - pz);
    int32_t b = fxmul(bz - pz, cx - px);
    return b - a;
}

/* func_060176FC: test player against one cylinder/box collision shape. */
static int solid_shape_test(const uint8_t *shape, int32_t scale,
                            int32_t ox, int32_t oy, int32_t oz,
                            int32_t flags_mask,
                            const int32_t prev[3], const int32_t cur[3],
                            int16_t rot_y, int16_t rot_z,
                            int32_t out_pos[3], int32_t out_local[2], int *out_hit)
{
    int32_t px = prev[0] - ox;
    int32_t py = prev[1] - oy;
    int32_t pz = prev[2] - oz;
    int32_t cx = cur[0] - ox;
    int32_t cy = (cur[1] - oy) + (2 << 16);
    int32_t cz = cur[2] - oz;
    int32_t s, c;

    if (rot_y != 0) {
        math_sincos(rot_y, &s, &c);
        s <<= 2;
        c <<= 2;
        int32_t npx = fxmul(c, px) - fxmul(s, pz);
        int32_t npz = fxmul(c, pz) + fxmul(s, px);
        px = npx;
        pz = npz;
        int32_t ncx = fxmul(c, cx) - fxmul(s, cz);
        int32_t ncz = fxmul(c, cz) + fxmul(s, cx);
        cx = ncx;
        cz = ncz;
    }
    if (rot_z != 0) {
        math_sincos(rot_z, &s, &c);
        s <<= 2;
        c <<= 2;
        int32_t npx = fxmul(c, px) + fxmul(s, py);
        int32_t npy = fxmul(c, py) - fxmul(s, px);
        px = npx;
        py = npy;
        int32_t ncx = fxmul(c, cx) + fxmul(s, cy);
        int32_t ncy = fxmul(c, cy) - fxmul(s, cx);
        cx = ncx;
        cy = ncy;
    }

    int16_t type = (int16_t)be16(shape);
    int32_t y0 = (int32_t)((int32_t)(int16_t)be16(shape + 2) * scale) - (32 << 16);
    if (cy < y0) return -1;
    int32_t y1 = (int32_t)((int32_t)(int16_t)be16(shape + 4) * scale) + (32 << 16);
    if (cy > y1) return -1;

    int hit = 0;
    if (type == 0) {
        int32_t rx = (int32_t)((int32_t)(int16_t)be16(shape + 6) * scale);
        int32_t rz = (int32_t)((int32_t)(int16_t)be16(shape + 8) * scale);
        int32_t rad = (int32_t)((int32_t)(int16_t)be16(shape + 10) * scale) + (8 << 16);
        cx -= rx;
        cz -= rz;
        int32_t r2 = (int32_t)(((int64_t)rad * rad) >> 32);
        int32_t d2 = (int32_t)(((int64_t)cx * cx) >> 32);
        if (d2 >= r2) return -1;
        d2 += (int32_t)(((int64_t)cz * cz) >> 32);
        if (d2 >= r2) return -1;

        if (py <= y0 + (4 << 16) && py < y1 - (4 << 16)) {
            hit = 4;
            cx += rx;
            cz += rz;
            cy = y0;
        } else if (py > y0 + (4 << 16) && py >= y1 - (4 << 16)) {
            hit = 2;
            cx += rx;
            cz += rz;
            cy = y1;
        } else {
            int16_t ang = math_atan2(cx, cz);
            math_sincos(ang, &s, &c);
            cx = rx + fxmul(c << 2, rad);
            cz = rz + fxmul(s << 2, rad);
            hit = 1;
        }
    } else {
        int32_t x0 = (int32_t)((int32_t)(int16_t)be16(shape + 6) * scale) - (8 << 16);
        if (cx < x0) return -1;
        int32_t z0 = (int32_t)((int32_t)(int16_t)be16(shape + 8) * scale) - (8 << 16);
        if (cz < z0) return -1;
        int32_t x1 = (int32_t)((int32_t)(int16_t)be16(shape + 10) * scale) + (8 << 16);
        if (cx > x1) return -1;
        int32_t z1 = (int32_t)((int32_t)(int16_t)be16(shape + 12) * scale) + (8 << 16);
        if (cz > z1) return -1;

        if (py <= y0 + (4 << 16) && py < y1 - (4 << 16)) {
            hit = 4;
            cy = y0;
        } else if (py > y0 + (4 << 16) && py >= y1 - (4 << 16)) {
            hit = 2;
            cy = y1;
        } else if (px > x0 + (4 << 16)) {
            if (px >= x1 - (4 << 16)) {
                if (pz <= z0) {
                    if (solid_cross(px, pz, cx, cz, x1, z0) >= 0) cx = x1;
                    else cz = z0;
                } else if (pz >= z1) {
                    if (solid_cross(px, pz, cx, cz, x1, z1) >= 0) cz = z1;
                    else cx = x1;
                } else {
                    cx = x1;
                }
            } else {
                if (pz <= z0 + (4 << 16)) cz = z0;
                else cz = z1;
            }
            hit = 1;
        } else {
            if (pz <= z0) {
                if (solid_cross(px, pz, cx, cz, x0, z0) >= 0) cz = z0;
                else cx = x0;
            } else if (pz >= z1) {
                if (solid_cross(px, pz, cx, cz, x0, z1) >= 0) cx = x0;
                else cz = z1;
            } else {
                cx = x0;
            }
            hit = 1;
        }
    }

    if (rot_z != 0) {
        math_sincos((int16_t)(-rot_z), &s, &c);
        s <<= 2;
        c <<= 2;
        int32_t ncx = fxmul(c, cx) + fxmul(s, cy);
        int32_t ncy = fxmul(c, cy) - fxmul(s, cx);
        cx = ncx;
        cy = ncy;
    }
    if (rot_y != 0) {
        math_sincos((int16_t)(-rot_y), &s, &c);
        s <<= 2;
        c <<= 2;
        int32_t ncx = fxmul(c, cx) - fxmul(s, cz);
        int32_t ncz = fxmul(c, cz) + fxmul(s, cx);
        cx = ncx;
        cz = ncz;
    }

    out_local[0] = cx;
    out_local[1] = cz;
    out_pos[0] = ox + cx;
    out_pos[1] = oy + cy;
    out_pos[2] = oz + cz;
    *out_hit = hit;
    return hit & flags_mask;
}

/* func_06017A98 / func_060179B4 / func_06017984: collide player against a
 * solid model's shape list. Returns -1 (none), 0 (wall), or 1 (top), and
 * optionally writes the last matched face bitmask (r14 / GBR+102) to out_hit. */
static int solid_collide(struct stage_play *sp, struct obj_node *obj,
                         uint32_t tbl_addr, int32_t scale,
                         int32_t ox, int32_t oy, int32_t oz,
                         int32_t flags_mask, int16_t rot_y, int16_t rot_z,
                         int *out_hit)
{
    int16_t res = -1;
    int hit_out = 0;
    const uint8_t *tbl = stage_mem(sp, tbl_addr, 4u);
    if (!tbl) {
        return -1;
    }
    int32_t bound = (int32_t)((int32_t)be32(tbl) * scale);
    uint32_t cur_addr = tbl_addr + 4u;

    if (stage_obj_near_player(sp, obj->b.x, obj->b.y, obj->b.z, bound) >= 0) {
        for (;;) {
            const uint8_t *ep = stage_mem(sp, cur_addr, 4u);
            if (!ep) break;
            int32_t saddr = (int32_t)be32(ep);
            if (saddr < 0) break;
            cur_addr += 4u;
            const uint8_t *shape = stage_mem(sp, (uint32_t)saddr, 14u);
            if (!shape) continue;

            uint32_t prev_idx = ((uint32_t)(sp->trail_head - 16u) & 0x0FF0u) >> 4;
            uint32_t head_idx = ((uint32_t)sp->trail_head & 0x0FF0u) >> 4;
            int32_t prev_pos[3] = {
                sp->trail[prev_idx].x, sp->trail[prev_idx].y, sp->trail[prev_idx].z
            };
            struct obj_node *pl = sp->pl_obj;
            int32_t cur_pos[3] = { pl->b.x, pl->b.y, pl->b.z };
            int32_t out_pos[3], out_local[2];
            int hit = 0;

            int r = solid_shape_test(shape, scale, ox, oy, oz, flags_mask,
                                     prev_pos, cur_pos, rot_y, rot_z,
                                     out_pos, out_local, &hit);
            if (r < 0) {
                continue;
            }
            if (r != 0) {
                if (pl->b.vy < 0) {
                    continue;
                }
                sp->trail[head_idx].x = out_pos[0];
                sp->trail[head_idx].y = out_pos[1];
                sp->trail[head_idx].z = out_pos[2];
                pl->b.x = out_pos[0];
                pl->b.y = out_pos[1];
                pl->b.z = out_pos[2];
                obj->b.draw_flags |= 8u;
                pl->b.draw_flags |= 8u;
                sp->pl.heading = 0;
                res = 1;
                hit_out = hit;
            } else {
                sp->trail[head_idx].x = out_pos[0];
                sp->trail[head_idx].y = out_pos[1];
                sp->trail[head_idx].z = out_pos[2];
                pl->b.x = out_pos[0];
                pl->b.y = out_pos[1];
                pl->b.z = out_pos[2];
                struct path_sample samp;
                path_eval(&sp->path, obj->b.course, obj->b.course_pos, &samp);
                int32_t s, c;
                math_sincos(samp.yaw, &s, &c);
                int32_t rx = fxmul(c << 2, out_local[0]) - fxmul(s << 2, out_local[1]);
                int32_t new_cpos = obj->b.course_pos + rx;
                sp->trail[head_idx].cp_rot = (uint32_t)new_cpos;
                pl->b.course_pos = new_cpos;
                pl->b.course = obj->b.course;
                if (res <= 0) {
                    res = 0;
                    hit_out = hit;
                }
            }
        }
    }

    if (res != 1) {
        /* func_06017984: clear standing-on-object flag if no longer on top. */
        if (obj->b.draw_flags & 8u) {
            obj->b.draw_flags &= (uint8_t)~8u;
            if (sp->pl_obj->b.draw_flags & 8u) {
                sp->pl_obj->b.draw_flags &= (uint8_t)~8u;
                sp->pl.action = 1;
            }
        }
    }
    if (res >= 0 && sp->pl_obj->b.work0[6] == 0) {
        if (sp->pl.inertia >= (4 << 16)) sp->pl.inertia = 4 << 16;
        if (sp->pl.thrust >= (4 << 16)) sp->pl.thrust = 4 << 16;
    }
    if (out_hit) {
        *out_hit = hit_out;
    }
    return res;
}

/* func_060167E8: register a solid object's boxes for the next frame. */
static void stage_add_solid(struct stage_play *sp, const struct obj_node *obj,
                            const uint8_t *boxes)
{
    if (!boxes || sp->next_n_solids >= GROUND_MAX_BOXES) {
        return;
    }
    struct ground_box *b = &sp->next_solids[sp->next_n_solids++];
    b->x = obj->b.x;
    b->y = obj->b.y;
    b->z = obj->b.z;
    b->rot_y = obj->b.rot_y;
    b->boxes = boxes;
}

/* .L0603E5DC: alternate OBJ_DRAW_HIDDEN between player_obj and player_obj_p2. */
static void mare_flicker_players(struct stage_play *sp)
{
    uint32_t sel = (sp->gs.tick_count >> 1) & 1u;
    struct obj_node *objs[2] = { sp->pl_obj, sp->p2.obj };
    for (uint32_t k = 0; k < 2u; k++) {
        if (!objs[k]) {
            continue;
        }
        if (k == sel) {
            objs[k]->b.draw_flags &= (uint8_t)~OBJ_DRAW_HIDDEN;
        } else {
            objs[k]->b.draw_flags |= OBJ_DRAW_HIDDEN;
        }
    }
}

/* func_0603E688: ease camera distance back out to 0x100 after mare clear. */
static void mare_cam_out_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    int16_t d = (int16_t)(sp->cam.dist + 2);
    if (d >= 0x0100) {
        sp->cam.dist = 0x0100;
        sp->pl_obj->b.draw_flags &= (uint8_t)~OBJ_DRAW_HIDDEN;
        obj_free(sys, obj);
        return;
    }
    sp->cam.dist = d;
    mare_flicker_players(sp);
}

/* func_0603E66C: hold close camera distance for 100 ticks. */
static void mare_cam_hold_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    uint16_t t = (uint16_t)(w0_s16(obj, 0) - 1);
    if (t == 0u) {
        obj->handler = mare_cam_out_handler;
        obj->handler_id = 0x0603E688u;
    } else {
        w0_set16(obj, 0, (int16_t)t);
    }
    mare_flicker_players(sp);
}

/* func_0603E638: pull camera distance in to 0xA0 on mare clear. */
static void mare_cam_in_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    int16_t d = (int16_t)(sp->cam.dist - 6);
    if (d < 0x00A0) {
        sp->cam.dist = 0x00A0;
        w0_set16(obj, 0, 0x0064);
        obj->handler = mare_cam_hold_handler;
        obj->handler_id = 0x0603E66Cu;
    } else {
        sp->cam.dist = d;
    }
    mare_flicker_players(sp);
}

/* func_06026728: mare-clear celebration pose for NiGHTS and player_obj_p2. */
static void player_mare_clear(struct stage_play *sp)
{
    struct obj_node *pl = sp->pl_obj;
    pl->b.work64 = (int32_t)(((uint32_t)(uint8_t)-76 << 24) |
                             ((uint32_t)pl->b.work64 & 0x00FFFFFFu));
    pl->b.rot_z = 0;
    w0_set16(pl, 4, 0);
    pl->b.vy = 0;
    memset(pl->b.work0, 0, 4);
    sp->pl.thrust = 0;
    sp->pl.inertia = 0;
    sp->pl.flags |= PLAYER_MOVE_LOCK | PLAYER_INPUT_LOCK;
    sp->pl.held = 0;
    sp->pl.trig = 0;
    sp->pl.trigger_pose = 0;
    sp->pl.hit_cooldown = 0;
    sp->pl.steer_lock = 0;
    if (sp->pl.mode == PLAYER_MODE_HOLD && sp->pl.held_obj) {
        sp->pl.held_obj->b.draw_flags &= (uint8_t)~2u;
    }
    sp->pl.mode = PLAYER_MODE_FLIGHT;
    sp->pl.anim.motion_req = 0x005F;
    sp->pl.motion_wait = 54;
    if (sp->p2.obj) {
        struct obj_node *p2 = sp->p2.obj;
        sp->p2.step = 3;
        p2->handler_id = 0x06022152u;
        p2->b.gouraud = 0x1909;
        p2->b.x = pl->b.x;
        p2->b.y = pl->b.y;
        p2->b.z = pl->b.z;
        p2->b.rot_x = pl->b.rot_x;
        p2->b.rot_y = pl->b.rot_y;
        p2->b.rot_z = pl->b.rot_z;
        sp->p2.ps.anim.motion_req = 0x0060;
        sp->p2.ps.anim.frame = 0;
        p2->b.draw_flags &= (uint8_t)~OBJ_DRAW_HIDDEN;
        /* func_06021F04: D_06021F28[stage >> 1] = 2 (Claris) or 1 (Elliot). */
        uint8_t ch = ((sp->gs.stage >> 1) & 1u) ? 1u : 2u;
        p2->b.work0[6] = ch;
        p2->b.work0[7] = (uint8_t)((ch << 4) | 1u);
    }
}

static void capture0_idle_handler(struct obj_sys *sys, struct obj_node *obj, void *user);

/* func_0603E964. D_0603EB54[stage / 2] selects a list of four
 * course positions and target heights. */
static int spawn_capture(struct stage_play *sp, unsigned mare)
{
    const uint8_t *list = stage_mem(sp, 0x0603EB54u + (sp->gs.stage >> 1) * 4u, 4);
    const uint8_t *entry = list ? stage_mem(sp, be32(list) + mare * 4u, 4) : NULL;
    const uint8_t *rec = entry ? stage_mem(sp, be32(entry), 8) : NULL;
    if (!rec) return 0;
    int failed;
    struct obj_node *cap = obj_alloc(&sp->gs.objs, OBJ_LIST_EFFECT, &failed);
    if (failed) return 0;
    cap->b.course = (int8_t)rec[3];
    cap->b.course_pos = (int32_t)be32(rec);
    int32_t y = (int32_t)be32(rec + 4);
    cap->b.work64 = y;
    path_place_obj(&sp->path, cap);
    int32_t floor, ceiling;
    ground_height(&sp->ground, cap->b.x, cap->b.z, y < 0 ? -y : y, &floor, &ceiling);
    cap->b.y = ceiling - 0x00300000;
    cap->handler = capture0_idle_handler;
    cap->handler_id = 0x0603F238u;
    sp->chips_needed = 20;
    return 1;
}

/* func_0603D9B6 / func_0603E438 / func_0603E4D0: Ideya Palace roof clamp,
 * solid box registration, child-to-NiGHTS dualization, and camera distance ease. */
static void palace_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    /* func_0603D9B6: only frees on state == -128; when out of the spawn window
     * (state != 0), clears D_060F30F4 (.L0603E120) and stays allocated so it
     * resumes immediately on re-entry without re-running func_0603D8A0. */
    if (obj->spawn_slot != 0u && obj->spawn_slot <= sp->spawn.count) {
        struct spawn_slot *sl = &sp->spawn.slots[obj->spawn_slot - 1u];
        if (sl->state == -128) {
            sl->state = 1;
            if (sp->palace == obj) {
                sp->palace = NULL;
            }
            obj_free(sys, obj);
            return;
        }
        if (sl->state != 0) {
            if (sp->palace == obj) {
                sp->palace = NULL;
            }
            return;
        }
    }
    sp->palace = obj;
    int32_t px = obj->b.x;
    int32_t py = obj->b.y;
    int32_t pz = obj->b.z;
    struct obj_node *pl = sp->pl_obj;

    /* func_0603D9E8: NiGHTS appears in the palace as the child comes near,
     * and the Nightmaren manager is told. */
    if (!sp->live.status && obj->b.anim_index == 0 && near_player(pl, px, py, pz, 0x01000000)) {
        obj->b.anim_index = 0xFF;        /* obj+14 */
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

    /* func_0603D9B6 lines 169-332: solid cylinder/box collision with the Palace. */
    int16_t pal_ry = (int16_t)((uint16_t)obj->b.rot_y +
        (uint16_t)(((uint16_t)obj->b.work0[12] << 8) | obj->b.work0[13]));
    if (pl->b.work0[6] != 0) {
        if (sp->dualized < 0) {
            int hit = solid_collide(sp, obj, 0x0603D920u, 0x00010000,
                                    px, py, pz, 4, pal_ry, obj->b.rot_z, NULL);
            if (hit == 0) {
                /* Bounce child back from locked Palace (0x0603DB1C). */
                sp->pl.anim.motion_req = 0x00AE;
                sp->pl.anim.motion_cur = 0;
                sp->pl.motion_wait = 0x009E;
                sp->pl.flags = 0x20u;
                sp->pl.held = 0;
                sp->pl.trig = 0;
                sp->pl.action = -127;
                sp->pl.thrust = (int32_t)0xFFFE0000;
                pl->b.vy = (int32_t)0xFFFE0000;
                int16_t ang = math_atan2(px - pl->b.x, pz - pl->b.z);
                pl->b.rot_y = (int16_t)(-ang);
                int32_t s, c;
                math_sincos(ang, &s, &c);
                pl->b.x = px - fxmul(0x00900000, c << 2);
                pl->b.z = pz - fxmul(0x00900000, s << 2);
            }
        } else {
            solid_collide(sp, obj, 0x0603D930u, 0x00010000,
                          px, py, pz, 4, pal_ry, obj->b.rot_z, NULL);
        }
    } else {
        solid_collide(sp, obj, 0x0603D94Cu, 0x00010000,
                      px, py, pz, 4, pal_ry, obj->b.rot_z, NULL);
    }

    if (sp->nights && sp->nights_size >= (0x0603D910u - 0x06004000u) + 14u) {
        stage_add_solid(sp, obj, sp->nights + (0x0603D910u - 0x06004000u));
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

    /* func_0603D9E8 .L0603DCC0: NiGHTS flying through the Palace, the same
     * way as last time, completes a lap: what was collected comes back. */
    int in_palace = (pl->b.y < py && near_2d(px - pl->b.x, pz - pl->b.z, 0x0400));
    if (in_palace) {
        if (sp->gs.freeze == 0 && pl->b.work0[6] == 0u) {
            int32_t d = path_dist(&sp->path, obj->b.course, obj->b.course_pos,
                                  pl->b.course, pl->b.course_pos);
            int8_t side = (d >= 0) ? 1 : -1;
            int8_t last = (int8_t)obj->b.work0[2];   /* the side NiGHTS was on */
            obj->b.work0[2] = (uint8_t)side;
            if (last != 0 && (last ^ side) < 0) {
                int8_t dir = (int8_t)obj->b.work0[3];   /* the way it last went through */
                obj->b.work0[3] = (uint8_t)side;
                if (dir == 0 || (dir ^ side) >= 0) {
                    /* Also clears play_state[11] and D_060DB55E. */
                    spawn_lap_reset(&sp->spawn, (int16_t)((uint32_t)pl->b.x >> 16),
                                    (int16_t)((uint32_t)pl->b.z >> 16));
                }
            }
        }
    } else {
        obj->b.work0[2] = 0;    /* .L0603DFEC */
    }

    /* Dualization & end-of-mare trigger (func_0603DC7A..func_0603DE18):
     * player below palace->y, within 2D squared distance 0x400 (func_06017440),
     * within +-0xA0 in Y, and play_state[9] >= 0. */
    if (sp->dualized >= 0 && pl->b.y < py &&
        ((uint32_t)pl->b.work64 >> 24) == 0u &&
        pl->b.y >= py - 0x00A00000 && pl->b.y < py + 0x00A00000) {
        int32_t dx = px - pl->b.x;
        int32_t dz = pz - pl->b.z;
        int32_t d2x = math_mul_hi(dx, dx);
        int32_t d2z = math_mul_hi(dz, dz);
        if (d2x < 0x0400 && d2x + d2z < 0x0400) {
            if (sp->dualized == 0) {
                sp->dualized = -1;
                if (pl->b.work0[6] != 0) {
                    player_enter_flight(&sp->pl, pl, &sp->pw,
                                        obj->b.course_pos, obj->b.course,
                                        py + (int32_t)0xFFB00000);
                    sfx_play(4, 1, 58);     /* 0x0603E486 */
                    sp->cam.yaw_offset = 0;
                    sp->cam_dist_ease = 1;
                }
                sp->gs.time_left = 0x1C20;
                /* func_0603E9D0(0): Nightmaren #0 stops following the player. */
                sp->nightmaren.mgr_mask |= 1u;
                sp->nightmaren.mgr_cmd = 1;
            } else {
                /* .L0603DE18: NiGHTS returns with a freed Ideya, starting the
                 * next mare. */
                sp->gs.time_left = 0x1C20;
                sp->dualized = -1;
                pl->b.course_pos = obj->b.course_pos;
                pl->b.y = py + (int32_t)0xFFB00000;
                if (sp->mare != 3 && pl->b.work0[6] == 0u) {
                    player_mare_clear(sp);
                    int failed = 0;
                    struct obj_node *mc = obj_alloc(sys, OBJ_LIST_EFFECT, &failed);
                    if (!failed) {
                        mc->handler = mare_cam_in_handler;
                        mc->handler_id = 0x0603E638u;
                    }
                }
                /* func_0603E9D0(mare + 1): Nightmaren #(mare+1) flies to Palace. */
                if (sp->mare == 0) {
                    sp->nightmaren.mgr_mask |= 2u;
                    sp->nightmaren.mgr_cmd = 1;
                }
                /* func_0603E74E: advance mare and update D_06018CBC branch flags. */
                if (sp->mare == 3 && sp->live.status) {
                    sp->live.status = LIVE_CLEAR;
                    return;
                }
                if (sp->mare < 3) {
                    sp->mare++;
                }
                if (sp->nights && sp->nights_size >= (0x0603ECE0u - 0x06004000u) + 28u) {
                    uint32_t bptr = be32(sp->nights + (0x0603ECE0u - 0x06004000u) +
                                         (uint32_t)(sp->gs.stage >> 1) * 4u);
                    const uint8_t *bp = stage_mem(sp, bptr + (uint32_t)sp->mare * 4u, 4u);
                    if (bp) {
                        sp->path.branch_flags = (uint16_t)(
                            (sp->path.branch_flags & be16(bp)) | be16(bp + 2));
                    }
                }
                /* func_0603E964: spawn the next mare's Ideya Capture. */
                spawn_capture(sp, sp->mare);
            }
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

/* func_0603D8A0: Ideya Palace init; saves placement rot_y in work0[12..13] and
 * places itself on the course path. */
static void palace_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    obj->b.work0[12] = (uint8_t)((uint16_t)obj->b.rot_y >> 8);
    obj->b.work0[13] = (uint8_t)obj->b.rot_y;
    path_place_obj(&sp->path, obj);
    obj->handler = palace_handler;
    obj->handler_id = 0x0603D9B6u;
}

/* func_0603D014 / func_0603D02C: static solid model (spawn_kind == 5). */
static void static_solid_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj)) {
        return;
    }
    if (sp->pl_obj->b.work0[6] != 0) {
        uint32_t tbl_addr = obj->b.work64;
        const uint8_t *hdr = stage_mem(sp, tbl_addr, 4u);
        if (hdr) {
            int32_t flags_mask = (int32_t)be32(hdr);
            int16_t raw_scale = (int16_t)(((uint16_t)obj->b.work0[4] << 8) | obj->b.work0[5]);
            int32_t scale = (int32_t)raw_scale << 8;
            int16_t ry = obj->b.rot_y;
            if (tbl_addr == 0x06041F8Cu) {
                ry = (int16_t)((uint16_t)ry + 0xC000u);
            }
            solid_collide(sp, obj, tbl_addr + 4u, scale,
                          obj->b.x, obj->b.y, obj->b.z,
                          flags_mask, ry, obj->b.rot_z, NULL);
        }
    }
    /* func_0603CF94: on draw passes, step any per-axis rotation in work0[0]. */
    if (sp->gs.draw_pass != 0u && obj->b.work0[0] != 0u) {
        int16_t step = (int16_t)(((uint16_t)obj->b.work0[2] << 8) | obj->b.work0[3]);
        uint8_t ops = obj->b.work0[0];
        while (ops != 0u) {
            uint8_t op = ops & 3u;
            ops >>= 2;
            if (op == 1u) obj->b.rot_x = (int16_t)(obj->b.rot_x + step);
            else if (op == 2u) obj->b.rot_y = (int16_t)(obj->b.rot_y + step);
            else if (op == 3u) obj->b.rot_z = (int16_t)(obj->b.rot_z + step);
        }
    }
}

/* func_0603D000: static solid model init. */
static void static_solid_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    obj->b.work0[6] = obj->b.work0[4];
    obj->b.work0[7] = obj->b.work0[5];
    obj->handler = static_solid_handler;
    obj->handler_id = 0x0603D014u;
}

/* Mark a spawned object's placement slot permanently collected (-2) and free it. */
static void stage_collect_free(struct stage_play *sp, struct obj_sys *sys,
                               struct obj_node *obj)
{
    if (obj->b.work0[1] == 0u && obj->spawn_slot != 0u &&
        obj->spawn_slot <= sp->spawn.count) {
        sp->spawn.slots[obj->spawn_slot - 1u].state = -2;
    }
    obj_free(sys, obj);
}

/* spr_anim_step (0x0601EF98): the next frame of a sprite script, (frame,
 * ticks) pairs ending in a negative frame. */
static void spr_anim_step(const struct stage_play *sp, struct obj_node *obj, uint32_t script)
{
    int t = (int8_t)obj->b.anim_timer - 1;
    if (t > 0) {
        obj->b.anim_timer = (uint8_t)t;
        return;
    }
    uint32_t i = (uint32_t)obj->b.anim_index * 4u;
    const uint8_t *s = stage_mem(sp, script + i, 4u);
    if (s == NULL) {
        return;
    }
    if ((int16_t)be16(s) < 0) {
        i = 0;
        s = stage_mem(sp, script, 4u);
        if (!s) {
            return;
        }
    }
    obj->b.frame = (int16_t)be16(s);
    obj->b.anim_timer = (uint8_t)be16(s + 2);
    obj->b.anim_index = (uint8_t)((i + 4u) >> 2);
}

/* Check scaled and rotated parts and their terminator within the same file. */
const uint8_t *stage_sprite_frame(const struct stage_play *sp, uint32_t gfx, unsigned frame,
                                  void (*visit)(const struct tex_entry *))
{
    uint32_t size;
    const uint8_t *table = stage_data(sp, gfx, &size);
    if (size < 2 || be16(table) > size || frame >= be16(table) / 2u) {
        return NULL;
    }
    unsigned off = be16(table + 2 * frame);
    if (off > INT16_MAX || off < be16(table)) {
        return NULL;
    }
    while (off + 2 <= size) {
        int id = (int16_t)be16(table + off);
        if (id <= 0) {
            return table;
        }
        if ((unsigned)id > sp->tex.n_sprite || off + 20 > size) return NULL;
        unsigned type = table[off + 9] & 15;
        if (type != 1 && type != 3) return NULL;
        if (visit) visit(&sp->tex.sprite[id-1]);
        off += 20;
    }
    return NULL;
}

static void draw_billboard(struct stage_play *sp, struct obj_body *b, int flying)
{
    if (!sp->draw || !sp->draw->zl) {
        return;
    }
    const uint8_t *frames = stage_sprite_frame(sp, b->gfx, b->frame, NULL);
    if (!frames) {
        return;
    }
    struct sprite_ctx ctx = {
        .mctx = sp->draw->ctx, .tex_table = sp->tex.sprite, .tex_count = sp->tex.n_sprite,
    };
    struct sprite_obj spr = {
        .frames = frames, .frame = b->frame, .scale_x = b->rot_x, .colr_or_pal = b->color,
        .flags = (uint16_t)b->draw_flags << 8, .gouraud_base = b->gouraud,
    };
    mtx_push(&sp->ms);
    if (flying) {
        const struct obj_body *pl = &sp->pl_obj->b;
        mtx_translate(&sp->ms, pl->x, pl->y, pl->z);
        if (b->work0[0] & 1u) mtx_rot_x(&sp->ms, b->rot_y);
        if (b->work0[0] & 2u) mtx_rot_y(&sp->ms, b->rot_y);
        if (b->work0[0] & 4u) mtx_rot_z(&sp->ms, b->rot_y);
        mtx_translate(&sp->ms, b->vx, b->vy, b->vz);
    } else {
        mtx_translate(&sp->ms, b->x, b->y, b->z);
    }
    sprite_draw_billboard(&ctx, &sp->ms, sp->draw->zl, &spr);
    b->draw_flags = (uint8_t)(spr.flags >> 8);
    mtx_pop(&sp->ms);
}

/* func_0603D108 and func_0603D170: scripted scenery in Spring Valley
 * advances every tick, fixed scenery in Splash Garden keeps its frame. */
static void scenery_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj)) {
        return;
    }
    if (obj->handler_id == 0x0603D108u) {
        spr_anim_step(sp, obj, be32(obj->b.work0));
    }
    if (sp->gs.draw_pass) {
        obj->b.rot_x = w0_s16(obj, 4);
        draw_billboard(sp, &obj->b, 0);
    }
}

/* Blue chips and yellow stars share the flight path in func_06042D30.
 * The sprite set also identifies the item once it leaves the stage list. */
#define CHIP_FRAMES 0x06013FCEu
#define STAR_FRAMES 0x06013DD4u

/* The SH-2 uses the product for the random bits, then adds the increment
 * to the saved state. */
static uint32_t stage_random(struct stage_play *sp)
{
    uint32_t product = sp->rng * 0x41C64E6Du;
    sp->rng = product + 0x3039u;
    return product;
}

static void item_credit(struct stage_play *sp, int star)
{
    live_event(sp, star ? LIVE_STAR : LIVE_CHIP, &sp->pl_obj->b);
    if (star) {
        if (sp->stars_held < 255u) sp->stars_held++;
    } else {
        if (sp->chips_held < 99u) sp->chips_held++;
    }
}

static void item_draw(struct stage_play *sp, struct obj_node *obj, int flying)
{
    spr_anim_step(sp, obj, obj->b.gfx == STAR_FRAMES ? 0x06013F84u : 0x06014076u);
    draw_billboard(sp, &obj->b, flying);
}

/* func_06042D30: on non-draw ticks the item closes in on the player
 * along a cosine curve. work64 holds the phase and its step, high half first. */
static void item_fly_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (sp->gs.draw_pass) {
        item_draw(sp, obj, 1);
        return;
    }
    int phase = b->work64 >> 16;
    if (phase > 0x4000) {
        int star = b->gfx == STAR_FRAMES;
        item_credit(sp, star);
        if (sp->live.status) sfx_play(star ? 4 : 5, 1, star ? 22 : 15);
        obj_free(sys, obj);
        return;
    }
    uint16_t step = (uint16_t)b->work64;
    phase += step;
    b->work64 = (phase << 16) | step;
    int32_t sn, cs;
    math_sincos((int16_t)phase, &sn, &cs);
    b->vx = fxmul(cs * 4, b->work68);
    b->vy = fxmul(cs * 4, b->work72);
    b->vz = fxmul(cs * 4, b->work76);
    const struct obj_body *pl = &sp->pl_obj->b;
    b->x = pl->x + b->vx;
    b->y = pl->y + b->vy;
    b->z = pl->z + b->vz;
    int spin = w0_s16(obj, 4);
    if (spin > -0x5FF && spin < 0x5FF) {
        spin += w0_s16(obj, 2);
        w0_set16(obj, 4, (int16_t)spin);
    }
    b->rot_y = (int16_t)(b->rot_y + spin);
}

/* func_060429E0, func_06042A90 and func_06042CC8. Keep the animation
 * running from the frame the stage object was showing. */
static void item_spawn_fly(struct stage_play *sp, struct obj_sys *sys, const struct obj_body *src)
{
    int failed;
    struct obj_node *n = obj_alloc(sys, OBJ_LIST_EFFECT, &failed);
    if (failed) {
        return;
    }
    const struct obj_body *pl = &sp->pl_obj->b;
    n->handler = item_fly_handler;
    n->handler_id = 0x06042D30u;
    n->b.gfx = src->gfx;
    n->b.rot_x = src->rot_x;
    n->b.gouraud = src->gfx == STAR_FRAMES ? 0x1B04 : 0;
    n->b.frame = src->frame;
    n->b.anim_index = src->anim_index;
    n->b.anim_timer = src->anim_timer;
    n->b.work0[0] = pl->work0[6] ? 2 : (uint8_t)(stage_random(sp) & 7u);
    n->b.work0[1] = 1;
    w0_set16(n, 2, (int16_t)((int)(stage_random(sp) & 0x1FFu) - 255));
    n->b.work64 = (int32_t)(stage_random(sp) & 0x1FFu) + 0x1FF;
    n->b.x = src->x;
    n->b.y = src->y;
    n->b.z = src->z;
    n->b.work68 = src->x - pl->x;
    n->b.work72 = src->y - pl->y;
    n->b.work76 = src->z - pl->z;
}

/* ---- Paraloops (asm/game/06017400.s) ----
 * The trail manager (func_06017F80) watches NiGHTS' trail for a loop: once
 * NiGHTS comes back within 16 units of a point at least 32 ticks behind,
 * it spawns a paraloop object over the trail since then. For one frame
 * the loop is live (D_060F30EC): items and enemies inside it are caught. */

/* func_06017C90: which player's live paraloop obj is inside, grown by
 * extra units, or -1. */
int stage_paraloop_hit(const struct stage_play *sp, const struct obj_node *obj, int32_t extra)
{
    const struct obj_node *lp = sp->paraloop;
    if (sp->paraloop_live == 0 || lp == NULL || lp->b.vz <= 8) {
        return -1;
    }
    int32_t r = lp->b.vz + extra;
    int32_t r2 = (int32_t)(int16_t)r * (int16_t)r;    /* muls.w */
    int32_t d = sq_hi(obj->b.x - lp->b.x);
    if (d >= r2) {
        return -1;
    }
    d += sq_hi(obj->b.y - lp->b.y);
    if (d >= r2) {
        return -1;
    }
    d += sq_hi(obj->b.z - lp->b.z);
    if (d >= r2) {
        return -1;
    }
    /* Also counts the catch for the bonus (D_0604DBB2). */
    return 0;
}

/* A paraloop object's fields: obj+0 (s16) ticks left to show; obj+32 (vx)
 * the trail point where it closed (a byte offset), obj+36 (vy) how many
 * trail points it spans, obj+40 (vz) its radius in whole units; x, y, z
 * and course_pos its centre. */
#define LOOP_TIMER 0

/* func_06018910: shows the paraloop for 30 ticks; it is live no more. */
static void paraloop_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    sp->paraloop_live = 0;
    int16_t t = (int16_t)(w0_s16(obj, LOOP_TIMER) - 1);
    if (t == 0) {
        obj_free(sys, obj);
        return;
    }
    w0_set16(obj, LOOP_TIMER, t);
    /* The rest draws the loop's line window. */
}

/* func_06018720: the paraloop's centre (the mean of the loop's trail
 * points) and radius (the farthest of every fourth point). Too small a
 * loop (under 12 units) is dropped. */
static void paraloop_form_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    int32_t n = obj->b.vy;
    int32_t sum[4] = { 0, 0, 0, 0 };
    uint32_t k = (uint32_t)obj->b.vx;
    for (int32_t i = 0; i < n; i++, k += 16u) {
        const struct trail_point *tp = &sp->trail[(k & 0x0FF0u) >> 4];
        sum[0] += (int16_t)((uint32_t)tp->x >> 16);
        sum[1] += (int16_t)((uint32_t)tp->y >> 16);
        sum[2] += (int16_t)((uint32_t)tp->z >> 16);
        sum[3] += (int16_t)(tp->cp_rot >> 16);
    }
    int32_t c[4];
    for (int a = 0; a < 4; a++) {
        c[a] = sum[a] / n;   /* DIVU, signed */
    }
    obj->b.x = (int32_t)((uint32_t)c[0] << 16);
    obj->b.y = (int32_t)((uint32_t)c[1] << 16);
    obj->b.z = (int32_t)((uint32_t)c[2] << 16);
    obj->b.course_pos = (int32_t)((uint32_t)c[3] << 16);
    /* (The nearest of them only goes into the score, D_060FFE70+4.) */
    int32_t far2 = 0;
    k = (uint32_t)obj->b.vx;
    for (uint32_t i = (uint32_t)n >> 2; i != 0; i--, k += 64u) {
        const struct trail_point *tp = &sp->trail[(k & 0x0FF0u) >> 4];
        int16_t dx = (int16_t)((int16_t)((uint32_t)tp->x >> 16) - c[0]);
        int16_t dy = (int16_t)((int16_t)((uint32_t)tp->y >> 16) - c[1]);
        int16_t dz = (int16_t)((int16_t)((uint32_t)tp->z >> 16) - c[2]);
        int32_t d2 = (int32_t)dx * dx + (int32_t)dy * dy + (int32_t)dz * dz;
        if (d2 > far2) {
            far2 = d2;
        }
    }
    int32_t r = (int32_t)math_sqrt((uint32_t)far2);
    if (sp->paraloop_bigger != 0) {
        r += r >> 1;
    }
    obj->b.vz = r;
    if (r < 12) {
        obj_free(sys, obj);
        return;
    }
    live_event(sp, LIVE_LOOP, &obj->b);
    sp->paraloop_live = -1;
    obj->b.rot_y = sp->pl_obj->b.rot_y;
    w0_set16(obj, LOOP_TIMER, 30);
    sfx_play(1, 1, 6);          /* 0x06018878 */
    /* Also: the loop's size for the score (D_060FFE70) and the
     * ring it draws (func_06018A14, on obj_list_stage). */
    obj->handler = paraloop_handler;
    obj->handler_id = 0x06018910u;
}

/* func_06018714: a new paraloop forms on its next run. */
static void paraloop_new_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    obj->handler = paraloop_form_handler;
    obj->handler_id = 0x06018720u;
}

/* func_06017C6C: d (16.16) within 16 units, axis by axis as the game sums. */
static int trail_near(int32_t dx, int32_t dy, int32_t dz)
{
    int32_t d = sq_hi(dx);
    if (d >= 0x100) {
        return 0;
    }
    d += sq_hi(dy);
    if (d >= 0x100) {
        return 0;
    }
    d += sq_hi(dz);
    return d < 0x100;
}

/* func_06017F80, the part after the ribbon (.L06018544): look back along
 * the trail since loop_tick for a loop NiGHTS has just closed. */
static void trail_find_loop(struct stage_play *sp, struct obj_sys *sys)
{
    const struct obj_node *pl = sp->pl_obj;
    if (sp->paraloop_live != 0 || sp->trail_mgr.loop_tick < 0) {
        return;
    }
    int32_t n = (int32_t)sp->gs.tick_count - sp->trail_mgr.loop_tick;
    if (n <= 0) {
        return;
    }
    if (n > 0x98) {
        n = 0x98;
    }
    if (sp->pl.mode == PLAYER_MODE_HOLD) {
        return;
    }
    uint32_t k = sp->trail_head;
    int32_t count = 0;
    /* Skip the points still near NiGHTS... */
    for (;;) {
        count++;
        k = (k - 16u) & 0x0FF0u;
        const struct trail_point *tp = &sp->trail[k >> 4];
        if (!trail_near(tp->x - pl->b.x, tp->y - pl->b.y, tp->z - pl->b.z)) {
            break;
        }
        if (--n == 0) {
            return;
        }
    }
    /* ...then find the first one back near it. */
    if (--n <= 0) {
        return;
    }
    for (;;) {
        count++;
        k = (k - 16u) & 0x0FF0u;
        const struct trail_point *tp = &sp->trail[k >> 4];
        if (trail_near(tp->x - pl->b.x, tp->y - pl->b.y, tp->z - pl->b.z)) {
            break;
        }
        if (--n == 0) {
            return;
        }
    }
    if (count < 32) {
        return;
    }
    sp->trail_mgr.loop_tick = (int32_t)sp->gs.tick_count;
    int failed = 0;
    struct obj_node *lp = obj_alloc(sys, OBJ_LIST_MANAGER, &failed);
    if (failed) return;
    lp->handler = paraloop_new_handler;
    lp->handler_id = 0x06018714u;
    lp->b.vx = (int32_t)k;
    lp->b.vy = count;
    lp->b.color = (uint16_t)sp->trail_mgr.turn_was;   /* obj+18 */
    sp->paraloop = lp;
    /* The ribbon behind NiGHTS also fades out here (D_060F6DF8). */
}

/* D_06042868 and D_06042B70. Attracted items fly to the player,
 * direct pickups count immediately. Both draw once more on a draw tick. */
static void item_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj)) {
        return;
    }
    const struct obj_body *b = &obj->b;
    int star = b->gfx == STAR_FRAMES;
    int attract = sp->live.attract_ticks || sp->pl_obj->b.work0[7] != 0;
    int fly = attract ? stage_obj_near_player(sp, b->x, b->y, b->z, 64 << 16) >= 0
                      : stage_paraloop_hit(sp, obj, star ? 48 : 16) >= 0;
    int direct = !attract && !fly && stage_obj_near_player(sp, b->x, b->y, b->z, 32 << 16) >= 0;
    if (fly) {
        item_spawn_fly(sp, sys, b);
    } else if (direct) {
        item_credit(sp, star);
        sfx_play(star ? 4 : 5, 1, star ? 22 : 15);
    }
    if (sp->gs.draw_pass) {
        item_draw(sp, obj, 0);
    }
    if (fly || direct) {
        stage_collect_free(sp, sys, obj);
    }
}

/* 06042EAC..060430FE. A paraloop reveals the bonus. Its width and
 * height overshoot in turn before it becomes collectible. */
static void hidden_bonus_handler(struct obj_sys *sys, struct obj_node *o, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, o) || sp->gs.freeze) return;
    struct obj_body *b = &o->b;
    if (!b->work64) {
        if (stage_paraloop_hit(sp, o, 16) < 0) return;
        b->work64 = 1;
        b->work68 = b->y;
        b->vx = b->vy = 0x2000;
        b->rot_x = 0;
        sfx_play(4, 1, 29);
    } else if (b->work64 < 24) {
        int t = ++b->work64;
        b->vx += t <= 12 || t > 20 ? 0x2000 : -0x2000;
        if (t <= 4 || t > 12) b->vy += t > 20 ? -0x2000 : 0x2000;
    } else if (stage_obj_near_player(sp, b->x, b->y, b->z, 32 << 16) >= 0) {
        if (o->handler_id == 0x06042E48) sp->paraloop_bigger = 600;
        if (o->handler_id == 0x06042E5C) sp->live.attract_ticks = 300;
        if (o->handler_id == 0x06042E70) sp->dash_stock = 99;
        sfx_play(4, 1, 28);
        live_event(sp, LIVE_BOOST, b);
        if (o->spawn_slot) sp->spawn.slots[o->spawn_slot-1].state = SPAWN_CONSUMED;
        obj_free(sys, o);
        return;
    }
    if (!sp->gs.draw_pass) {
        int32_t sn, cs;
        b->work72 = (uint16_t)(b->work72 + 0x400);
        math_sincos(b->work72, &sn, &cs);
        b->y = b->work68 + sn*32;
        math_sincos((uint32_t)b->y*4, &sn, &cs);
        b->rot_x = math_fxmul(sn, 0x5555);
    }
}

/* 060436C0. The local offset expands while the whole piece follows
 * a ballistic arc. The final 20 steps flash on alternate pictures. */
static void fragment_handler(struct obj_sys *sys, struct obj_node *o, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &o->b;
    if (sp->gs.draw_pass) {
        if (sp->draw && sp->draw->zl && (b->anim_timer <= 40 || (b->anim_timer & 1)))
            live_scenery(sp, o);
        return;
    }
    if (sp->gs.freeze) return;
    if (b->anim_timer == 60) {
        obj_free(sys, o);
        return;
    }
    b->anim_timer++;
    b->work64 += b->work68;
    if (b->anim_index & 1) b->rot_x += 0x800;
    if (b->anim_index & 2) b->rot_y += 0x800;
    b->rot_z += 0x800;
    b->x += b->vx;
    b->z += b->vz;
    b->vy += 0x8000;
    b->y += b->vy;
}

/* 060437D4 projects the impulse through the path at the impact point.
 * The Saturn stores the horizontal components as whole units. */
static void spawn_fragments(struct stage_play *sp, const struct obj_body *src)
{
    const uint8_t *models = gmem_at(&sp->mem, 0x0608BFCC, 19*4);
    if (!models) return;
    const struct obj_body *pl = &sp->pl_obj->b;
    struct path_sample start, end;
    path_eval(&sp->path, pl->course, pl->course_pos, &start);
    path_eval(&sp->path, pl->course, pl->course_pos + pl->vx, &end);
    for (unsigned i = 0; i < 19; ++i) {
        int failed;
        struct obj_node *o = obj_alloc(&sp->gs.objs, OBJ_LIST_EFFECT, &failed);
        if (failed) break;
        o->handler_id = 0x060436C0;
        o->handler = fragment_handler;
        struct obj_body *b = &o->b;
        b->x = src->x;
        b->y = src->y;
        b->z = src->z;
        b->vx = (end.x - start.x) & ~65535;
        b->vz = (end.z - start.z) & ~65535;
        b->vy = pl->vy - 8*65536;
        b->work64 = 65536;
        b->work68 = stage_random(sp) & (i ? 0x1FFF : 0x4FFF);
        b->anim_index = stage_random(sp) & 7;
        b->frame = i;
        b->gfx = be32(models + i*4);
        b->gouraud = src->gouraud;
        b->rot_x = src->rot_x;
        b->rot_z = src->rot_z;
        w0_set16(o, 10, src->rot_y);
    }
}

static void reflect_flight(struct stage_play *sp)
{
    struct obj_body *pl = &sp->pl_obj->b;
    pl->rot_z += 0x8000;
    w0_set16(sp->pl_obj, 4, w0_s16(sp->pl_obj, 4) + 0x8000);
    sp->pl.inertia_ang += 0x8000;
    sp->pl.pitch_ang += 0x8000;
    pl->vx = -pl->vx;
    pl->vy = -pl->vy;
}

/* 06043378/06043488. Register the touch sphere until a dash or release
 * sets bit 2. Only a dash (bit 4) carries straight through the object. */
static void breakable_handler(struct obj_sys *sys, struct obj_node *o, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, o) || sp->gs.freeze) return;
    struct obj_body *b = &o->b, *pl = &sp->pl_obj->b;
    if (sp->gs.stage == 6 && pl->work0[7]) return;
    if (!(b->draw_flags & 4)) {
        touch_add(&sp->touch, o, 90, TOUCH_RIDE | TOUCH_GRAB);
        return;
    }
    if (!(b->draw_flags & 16)) reflect_flight(sp);
    pl->course_pos -= pl->vx*8;
    pl->y -= pl->vy*4;
    sfx_play(3, 1, 61);
    spawn_fragments(sp, b);
    for (int i = 0; i < 8; ++i) {
        struct obj_body chip = { .gfx = CHIP_FRAMES, .rot_x = 256 };
        chip.x = b->x + (int32_t)(stage_random(sp) & 0x7FFFFF) - 0x3FFFFF;
        chip.y = b->y + (int32_t)(stage_random(sp) & 0x7FFFFF) - 0x3FFFFF;
        chip.z = b->z + (int32_t)(stage_random(sp) & 0x7FFFFF) - 0x3FFFFF;
        item_spawn_fly(sp, sys, &chip);
    }
    if (o->spawn_slot) sp->spawn.slots[o->spawn_slot-1].state = SPAWN_CONSUMED;
    obj_free(sys, o);
}

/* PRG3P D39C. The chip is visible for 16 steps before it can be
 * collected. Afterwards it shares the regular item collision path. */
static void forest_chip_handler(struct obj_sys *sys, struct obj_node *o, void *user)
{
    struct stage_play *sp = user;
    if (sp->gs.freeze) return;
    if (o->b.work64 > 0) {
        if (sp->gs.draw_pass) item_draw(sp, o, 0);
        else if (--o->b.work64) path_place_obj(&sp->path, o);
        return;
    }
    if (--o->b.work68 <= 0) obj_free(sys, o);
    else item_handler(sys, o, user);
}

/* PRG3P D4CC. Sixteen pieces share a falling origin. The overlay
 * chooses one of three horizontal and vertical rates for each piece. */
static void forest_burst_handler(struct obj_sys *sys, struct obj_node *o, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &o->b;
    if (sp->gs.freeze) return;
    if (sp->gs.draw_pass) {
        if (b->anim_timer >= 30) obj_free(sys, o);
        else if (sp->draw && sp->draw->zl) live_scenery(sp, o);
        return;
    }
    b->vy += 0x8000;
    b->x += b->vx;
    b->y += b->vy;
    b->z += b->vz;
    b->anim_timer++;
}

static void forest_breakable_handler(struct obj_sys *sys, struct obj_node *o, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, o) || sp->gs.freeze) return;
    struct obj_body *b = &o->b, *pl = &sp->pl_obj->b;
    if (b->draw_flags & 4) {
        if (!(b->draw_flags & 16)) reflect_flight(sp);
    } else if ((b->draw_flags & 2) || be32(pl->work0) < 0xA0000 ||
               stage_obj_near_player(sp, b->x, b->y, b->z, 56 << 16) < 0) {
        touch_add(&sp->touch, o, 56, TOUCH_GRAB | TOUCH_RIDE);
        return;
    }
    int failed;
    struct obj_node *chip = obj_alloc(sys, OBJ_LIST_EFFECT, &failed);
    if (!failed) {
        chip->handler = forest_chip_handler;
        chip->handler_id = 0x06043804;
        chip->b = (struct obj_body){ .x=b->x, .y=b->y, .z=b->z, .course=b->course,
            .course_pos=b->course_pos, .gfx=CHIP_FRAMES, .rot_x=256, .work64=16, .work68=512 };
    }
    struct obj_node *burst = obj_alloc(sys, OBJ_LIST_EFFECT, &failed);
    if (!failed) {
        int32_t sn, cs;
        math_sincos(pl->rot_y, &sn, &cs);
        burst->handler = forest_burst_handler;
        burst->handler_id = 0x060BD4CC;
        burst->b = (struct obj_body){ .x=b->x, .y=b->y, .z=b->z, .gouraud=b->gouraud,
            .vx=2*math_fxmul(cs, pl->vx), .vy=pl->vy - 8*65536, .vz=-2*math_fxmul(sn, pl->vx),
            .rot_x=pl->rot_x, .rot_z=w0_s16(sp->pl_obj, 4), .anim_index=sp->rng & 31 };
    }
    pl->course_pos -= pl->vx*8;
    pl->y -= pl->vy*4;
    sfx_play(3, 3, 13);
    stage_collect_free(sp, sys, o);
}

/* D6AC. Some placements are decorative, some are grips and the
 * remainder are collidable. The roll field selects the behaviour. */
static void forest_grip_handler(struct obj_sys *sys, struct obj_node *o, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, o) || !o->b.rot_x) return;
    if (o->b.rot_z)
        solid_collide(sp, o, 0x060BD744, 65536, o->b.x, o->b.y, o->b.z, 4, o->b.rot_y, 0, NULL);
    else
        touch_add(&sp->touch, o, 64, TOUCH_RIDE | TOUCH_GRAB | TOUCH_DASH_GRAB);
}

/* D_06042850 and D_06042B50. */
static void item_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    int star = obj->handler_id == 0x06042B50u;
    w0_set16(obj, 0, 0);
    obj->b.gfx = star ? STAR_FRAMES : CHIP_FRAMES;
    obj->b.rot_x = star ? 0x180 : 0x100;
    obj->handler = item_handler;
    obj->handler_id = star ? 0x06042B70u : 0x06042868u;
}

/* func_06017400: 2D XZ sphere check against player_obj. */
static int stage_obj_near_player_2d(const struct stage_play *sp,
                                    int32_t ox, int32_t oz, int32_t rad)
{
    const struct obj_node *pl = sp->pl_obj;
    int32_t r2 = (int32_t)(((int64_t)rad * rad) >> 32);
    int32_t dx = pl->b.x - ox;
    int32_t d2 = (int32_t)(((int64_t)dx * dx) >> 32);
    if (d2 >= r2) return -1;
    int32_t dz = pl->b.z - oz;
    d2 += (int32_t)(((int64_t)dz * dz) >> 32);
    if (d2 >= r2) return -1;
    return 0;
}

/* func_06031DE0: step v toward target by step. */
static int32_t step_toward(int32_t v, int32_t target, int32_t step)
{
    if (v > target) {
        v -= step;
        return (v <= target) ? target : v;
    }
    v += step;
    return (v >= target) ? target : v;
}

/* func_060267F8: lock player into Ideya Capture impact pose. */
static void player_capture_lock(struct stage_play *sp)
{
    struct obj_node *pl = sp->pl_obj;
    pl->b.work64 = (int32_t)(((uint32_t)pl->b.work64 & 0x00FFFFFFu) | (0xB4u << 24));
    pl->b.rot_z = 0;
    pl->b.vy = 0;
    sp->pl.thrust = 0;
    sp->pl.flags |= (PLAYER_MOVE_LOCK | PLAYER_INPUT_LOCK);
    sp->pl.held = 0;
    sp->pl.trig = 0;
    if (pl->b.work0[6] == 1u || pl->b.work0[6] == 2u) {
        sp->pl.anim.motion_req = 75;
        sp->pl.motion_wait = 0x0083;
        sp->pl.action = 1;
        return;
    }
    sp->pl.trigger_pose = 0;
    sp->pl.hit_cooldown = 0;
    sp->pl.steer_lock = 0;
    sp->pl.mode = PLAYER_MODE_FLIGHT;
    sp->pl.anim.motion_req = 72;
    sp->pl.motion_wait = 54;
}

/* func_0603F714: Ideya Capture #0 exploding after chips_needed hits 0. */
static void capture0_break_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    int32_t fl, cl;
    ground_height(&sp->ground, obj->b.x, obj->b.z, obj->b.y, &cl, &fl);
    obj->b.vy += 0x00003000;
    obj->b.y += obj->b.vy;
    if (obj->b.y >= fl) {
        obj->b.y = fl;
        obj->b.vy = (-obj->b.vy) >> 1;
    }
    int16_t t = (int16_t)(((uint16_t)obj->b.work0[8] << 8) | obj->b.work0[9]);
    t--;
    if (t < 0) {
        sp->cam.ctrl_flags &= ~1u;
        if (sp->pl_obj->b.work0[6] == 0u) {
            sp->cam_dist_ease = 1;
        }
        sp->nightmaren.mgr_mask = 2u;
        sp->nightmaren.mgr_cmd = 6;
        obj_free(sys, obj);
        return;
    }
    obj->b.work0[8] = (uint8_t)((uint16_t)t >> 8);
    obj->b.work0[9] = (uint8_t)t;
}

/* func_0603F5CC: Ideya Capture #0 absorbing NiGHTS' blue chips. */
static void capture0_absorb_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    int16_t t = (int16_t)(((uint16_t)obj->b.work0[8] << 8) | obj->b.work0[9]);
    t--;
    int extra_nudge = 0;
    if (t < 0) {
        /* In func_0603F5CC, setting handler = func_0603F238 clobbers r0 with
         * 0x0603F238 (>= 0x0070), so the t >= 0x70 nudge runs once more. */
        sp->cam.ctrl_flags &= ~1u;
        obj->handler = capture0_idle_handler;
        obj->handler_id = 0x0603F238u;
        extra_nudge = 1;
    }
    obj->b.work0[8] = (uint8_t)((uint16_t)t >> 8);
    obj->b.work0[9] = (uint8_t)t;
    if (t >= 0x0070 || extra_nudge) {
        struct obj_node *pl = sp->pl_obj;
        pl->b.course_pos += obj->b.vx;
        pl->b.x += obj->b.vx;
        pl->b.y += obj->b.vy;
        pl->b.z += obj->b.vz;
    }
    if (t == 108) {
        int32_t rem = sp->chips_needed - (int32_t)sp->chips_held;
        if (rem <= 0) {
            sp->chips_held = (uint8_t)(-rem);
            live_event(sp, LIVE_BREAK, &obj->b);
            sp->chips_needed = 0;
            sp->dualized = 1;
            obj->b.vy = (int32_t)0xFFFC0000;
            obj->b.work0[8] = 0;
            obj->b.work0[9] = 0x6Cu;
            obj->handler = capture0_break_handler;
            obj->handler_id = 0x0603F714u;
            sfx_play(4, 1, 32); /* 0x0603F6B6 */
            return;
        }
        sp->chips_held = 0;
        sp->chips_needed = rem;
    }
}

/* func_0603F238: Ideya Capture #0 active and waiting for blue chips. */
static void capture0_idle_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (sp->dualized == 1) {
        obj_free(sys, obj);
        return;
    }
    struct obj_node *pl = sp->pl_obj;
    sp->nightmaren.target_x = obj->b.x;
    sp->nightmaren.target_y = obj->b.y - 0x00500000;
    sp->nightmaren.target_z = obj->b.z;

    if (pl->b.work0[6] != 0u) {
        int32_t cl, fl;
        ground_height(&sp->ground, obj->b.x, obj->b.z, obj->b.y, &cl, &fl);
        obj->b.y = step_toward(obj->b.y, fl + (int32_t)0xFFD00000, 0x00038000);
    } else if (obj->b.work64 < 0) {
        obj->b.y = step_toward(obj->b.y, -obj->b.work64, 0x00038000);
    } else if (stage_obj_near_player_2d(sp, obj->b.x, obj->b.z, 0x01000000) < 0) {
        int32_t cl, fl;
        ground_height(&sp->ground, obj->b.x, obj->b.z, obj->b.y, &cl, &fl);
        int32_t lo = cl + 0x01100000;
        int32_t hi = fl - 0x00300000;
        int32_t ty = pl->b.y + 0x00C40000;
        if (ty < lo) ty = lo;
        if (ty >= hi) ty = hi;
        obj->b.y = step_toward(obj->b.y, ty, 0x00038000);
    }

    if (((uint32_t)pl->b.work64 >> 24) != 0u) {
        return;
    }
    if (pl->b.work0[6] != 0u) {
        if (stage_obj_near_player(sp, obj->b.x, obj->b.y - 0x00C00000,
                                  obj->b.z, 0x00600000) == 0 &&
            sp->chips_held != 0u) {
            player_capture_lock(sp);
            obj->b.vx = (obj->b.x - pl->b.x) >> 4;
            obj->b.vy = (obj->b.y - 0x00C00000 - pl->b.y) >> 4;
            obj->b.vz = (obj->b.z - pl->b.z) >> 4;
            obj->b.work0[8] = 0;
            obj->b.work0[9] = 0x80u;
            obj->handler = capture0_absorb_handler;
            obj->handler_id = 0x0603F5CCu;
        }
    } else {
        if (stage_obj_near_player(sp, obj->b.x, obj->b.y - 0x00C00000,
                                  obj->b.z, 0x00400000) == 0 &&
            sp->chips_held != 0u) {
            player_capture_lock(sp);
            int32_t dist = path_dist(&sp->path, obj->b.course, obj->b.course_pos,
                                     pl->b.course, pl->b.course_pos);
            obj->b.vx = -(dist >> 4);
            obj->b.vy = (obj->b.y - 0x00C00000 - pl->b.y) >> 4;
            obj->b.vz = 0;
            obj->b.work0[8] = 0;
            obj->b.work0[9] = 0x80u;
            sp->cam.ctrl_flags |= 1u;
            obj->handler = capture0_absorb_handler;
            obj->handler_id = 0x0603F5CCu;
        }
    }
}

/* ---- Ocean (stage 6) geyser (PRG4P 0x060B0528 / 0x060B0554 / 0x060B08A0) ---- */

static int32_t rd_w0_i32(const struct obj_node *o, int off)
{
    return (int32_t)(((uint32_t)o->b.work0[off] << 24) |
                     ((uint32_t)o->b.work0[off + 1] << 16) |
                     ((uint32_t)o->b.work0[off + 2] << 8) |
                     (uint32_t)o->b.work0[off + 3]);
}

static void wr_w0_i32(struct obj_node *o, int off, int32_t v)
{
    uint32_t u = (uint32_t)v;
    o->b.work0[off] = (uint8_t)(u >> 24);
    o->b.work0[off + 1] = (uint8_t)(u >> 16);
    o->b.work0[off + 2] = (uint8_t)(u >> 8);
    o->b.work0[off + 3] = (uint8_t)u;
}

static void geyser_drop_step_y(struct stage_play *sp, struct obj_node *obj)
{
    if (sp->live.status) {
        const uint8_t *pair = stage_mem(sp, 0x060B0888 + obj->b.work0[0]*8, 8);
        if (pair) {
            obj->b.gfx = be32(pair);
            spr_anim_step(sp, obj, be32(pair+4));
        }
    }
    if (sp->gs.draw_pass != 0u) {
        int32_t dy = obj->b.vy;
        if (dy < (int32_t)0xFFF00000) {
            dy = (int32_t)0xFFF00000;
        }
        obj->b.y += dy;
        if (sp->live.status) {
            obj->b.rot_x = 256;
            draw_billboard(sp, &obj->b, 0);
        }
    }
}

static void geyser_drop_fade(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    obj->b.vy += 0x00002800;
    int16_t t = (int16_t)(((uint16_t)obj->b.work0[2] << 8) | obj->b.work0[3]);
    t--;
    if (t == 0) {
        obj_free(sys, obj);
        return;
    }
    obj->b.work0[2] = (uint8_t)((uint16_t)t >> 8);
    obj->b.work0[3] = (uint8_t)t;
    geyser_drop_step_y(sp, obj);
}

static void geyser_drop_fall(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    obj->b.vy += 0x00002800;
    if (obj->b.vy >= 0x00020000) {
        obj->b.anim_index = 0;
        obj->b.work0[0] = 2;
        obj->b.work0[2] = 0;
        obj->b.work0[3] = 16;
        obj->handler = geyser_drop_fade;
        obj->handler_id = 0x060B0958u;
    }
    geyser_drop_step_y(sp, obj);
}

static void geyser_drop_rise(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    int32_t pidx = obj->b.work64;
    if (pidx >= 0 && pidx < OBJ_POOL_COUNT) {
        struct obj_node *par = &sys->pool[pidx];
        int32_t py = rd_w0_i32(par, 4);
        if (py >= 0 && obj->b.y < py) {
            int32_t push = obj->b.vy >> 1;
            if (push < sp->push_vy) {
                sp->push_vy = push;
            }
            obj->b.vy -= (obj->b.vy >> 2);
            par->b.anim_index = 0xFFu;
        }
    }
    obj->b.vy += 0x00002800;
    if (obj->b.vy >= (int32_t)0xFFFE0000) {
        obj->b.anim_index = 0;
        obj->b.work0[0] = 1;
        obj->handler = geyser_drop_fall;
        obj->handler_id = 0x060B0924u;
    }
    geyser_drop_step_y(sp, obj);
}

static void geyser_drop_init(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    obj->b.anim_index = 0;
    obj->b.work0[0] = 0;
    obj->handler = geyser_drop_rise;
    obj->handler_id = 0x060B08B8u;
}

static void geyser_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (obj->b.anim_timer == 0u) {
        if (spawn_check_despawn(&sp->spawn, sys, obj)) {
            return;
        }
    }
    struct obj_node *pl = sp->pl_obj;
    if (obj->b.anim_timer == 0u) {
        int16_t cnt = (int16_t)((uint32_t)obj->b.work76 >> 16);
        if (obj->b.anim_index != 0u && (sp->gs.tick_count & 15u) == 0u) {
            sfx_play(3, 3, 11); /* PRG4P 0x060B0716 */
        }
        if (obj->b.anim_index != 0u && pl->b.work0[6] == 0u &&
            pl->b.course == obj->b.course) {
            sp->pl.thrust -= (sp->pl.thrust >> 4);
            cnt++;
            if (cnt >= 30) {
                sp->pl.anim.motion_req = 103;
                cnt = 0;
                obj->b.anim_timer = 1u;
                obj->b.vx = pl->b.vx >> 1;
                obj->b.vy = (int32_t)0xFFE80000 - fxmul(0x00000800, pl->b.y - obj->b.y);
                obj->b.vz = (int32_t)0xFFF80000;
                obj->b.work64 = pl->b.y;
                obj->b.work68 = 0;
                obj->b.work72 = 0;
            }
        }
        obj->b.anim_index = 0u;
        if (stage_obj_near_player_2d(sp, obj->b.x, obj->b.z, 0x00200000) >= 0) {
            if (cnt != 0) {
                cnt++;
            }
            wr_w0_i32(obj, 4, pl->b.y + 0x00100000);
        } else {
            wr_w0_i32(obj, 4, -1);
            cnt = 0;
        }
        obj->b.work76 = (int32_t)(((uint32_t)(uint16_t)cnt << 16) |
                                  ((uint32_t)obj->b.work76 & 0xFFFFu));
    } else {
        if (pl->b.work0[6] == 0u) {
            obj->b.work68 += obj->b.vx;
            obj->b.vy += 0x00006000;
            obj->b.work64 += obj->b.vy;
            obj->b.work72 += obj->b.vz;
            if (obj->b.work72 > (int32_t)0xFE000000) {
                sp->pl.flags |= PLAYER_FREE_FLIGHT;
                pl->b.x = obj->b.x - obj->b.work68;
                pl->b.y = obj->b.work64;
                pl->b.z = obj->b.z + obj->b.work72;
            } else {
                int32_t ofs = (obj->b.course == 6) ? (int32_t)0xFD6F0000 : 0x07910000;
                pl->b.course_pos = obj->b.course_pos + ofs + obj->b.work68;
                pl->b.course = 9;
                sp->pl.grav_y = obj->b.vy;
                pl->b.vy = obj->b.vy;
                sp->pl.flags &= (uint8_t)~PLAYER_FREE_FLIGHT;
                obj->b.anim_timer = 0u;
                sp->pl.anim.motion_req = 23;
            }
        } else {
            sp->pl.grav_y = obj->b.vy;
            pl->b.vy = obj->b.vy;
            sp->pl.flags &= (uint8_t)~PLAYER_FREE_FLIGHT;
            obj->b.anim_timer = 0u;
            sp->pl.anim.motion_req = 23;
        }
    }

    if ((sp->gs.tick_count & 1u) != 0u) {
        int failed = 0;
        struct obj_node *d = obj_alloc(sys, OBJ_LIST_EFFECT, &failed);
        if (!failed) {
            d->handler = geyser_drop_init;
            d->handler_id = 0x060B08A0u;
            d->b.work64 = (int32_t)(obj - sys->pool);
            d->b.x = obj->b.x;
            d->b.y = obj->b.y + (int32_t)0xFFF00000;
            d->b.z = obj->b.z;
            uint32_t seed = ((uint32_t)(uint16_t)obj->b.work16 << 16) | obj->b.color;
            if (seed == 0u) {
                seed = 0x2A6D365Au;
            }
            uint32_t r9 = seed * 41u;
            uint32_t r0 = (r9 & 0xFFFFu) + ((r9 >> 16) | (r9 << 16));
            uint32_t next = (r0 >> 16) | (r0 << 16);
            if (r0 == next) {
                next = (uint32_t)(-(int32_t)r0);
            }
            obj->b.work16 = (int16_t)(next >> 16);
            obj->b.color = (uint16_t)next;
            int32_t jitter = (int32_t)((r0 & 0x0001FFFFu) - 0x0000FFFFu);
            d->b.vy = rd_w0_i32(obj, 0) + jitter;
        }
    }
}

static void geyser_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    int16_t raw = (int16_t)(((uint16_t)obj->b.work0[4] << 8) | obj->b.work0[5]);
    int32_t base_vy = fxmul((int32_t)raw << 8, (int32_t)0xFFF00000);
    wr_w0_i32(obj, 0, base_vy);
    wr_w0_i32(obj, 4, -1);
    obj->b.anim_timer = 0u;
    obj->b.work76 = 0;
    obj->handler = geyser_handler;
    obj->handler_id = 0x060B0554u;
}

/* The ground clamp a hopping enemy uses (PRG2P 0x060BD6AE): returns 1, with
 * obj sitting on the floor (18 units up) or under the ceiling, if it is
 * not in the air. */
static int hopper_clamp(const struct stage_play *sp, struct obj_node *obj)
{
    /* ground_height's first result is the ceiling (r4), its second the
     * ground (r5); y grows downward. */
    int32_t top, ground;
    ground_height(&sp->ground, obj->b.x, obj->b.z, obj->b.y, &top, &ground);
    int32_t rest = ground - (18 << 16);
    if (top > obj->b.y) {
        obj->b.y = top;
        return 1;
    }
    if (rest >= obj->b.y) {
        return 0;
    }
    obj->b.y = rest;
    return 1;
}

/* ---- Snow (stage 2): the hopping snowman (PRG2P 0x060BD020 / 0x060BD0A0) ----
 * Waits hopping back and forth along the course until NiGHTS comes level
 * with it, then throws snowballs. It offers itself to NiGHTS' touch list:
 * a dash knocks it away. Its work bytes: */
#define HOP_STATE   4   /* 0 hopping, 1 seen NiGHTS, 2 throwing; -1 knocked, -2 held */
#define HOP_MARE    5   /* the mare it belongs to: rot_z >> 12 */
#define HOP_LANDS   6   /* s16: landings since it last turned round */
#define HOP_TIMER   8
#define HOP_THROWN  9
#define HOP_ONFLOOR 10
#define HOP_AIRBORNE 11
#define HOP_DELAY  12   /* ticks left before the next hop */

/* PRG2P 0x060BD4CC: one tick of hopping. Lands every 48 ticks; every
 * second landing near NiGHTS (or every other one) it turns round. */
static void hopper_hop(struct stage_play *sp, struct obj_node *obj)
{
    if (hopper_clamp(sp, obj)) {
        obj->b.work0[HOP_ONFLOOR] = 2;
        return;
    }
    int8_t delay = (int8_t)(obj->b.work0[HOP_DELAY] - 1);
    obj->b.work0[HOP_DELAY] = (uint8_t)delay;
    if (delay < 0) {
        obj->b.work0[HOP_DELAY] = 0xFF;
        obj->b.work0[HOP_AIRBORNE] = 1;
        obj->b.course_pos += obj->b.vx;
        int32_t top, ground;
        ground_height(&sp->ground, obj->b.x, obj->b.z, obj->b.y, &top, &ground);
        int32_t vy = obj->b.vy + 0x6000;
        obj->b.anim_index = (vy >= 0) ? 5u : 6u;
        obj->b.vy = vy;
        obj->b.y += vy;
        int32_t rest = ground - (18 << 16);
        if (rest < obj->b.y) {
            /* Landed: the next hop, and maybe turn to face NiGHTS. */
            obj->b.work0[HOP_AIRBORNE] = 0;
            obj->b.vy = (int32_t)0xFFEE0000;
            obj->b.y = rest;
            obj->b.anim_index = 7;
            obj->b.work0[HOP_DELAY] = 14;
            const struct obj_node *pl = sp->pl_obj;
            int32_t d = path_dist(&sp->path, obj->b.course, obj->b.course_pos,
                                  pl->b.course, pl->b.course_pos);
            int32_t near = 600 << 16;
            if (pl->b.vx > 0) {
                if (d <= 0 && d >= -near && obj->b.vx <= 0) {
                    w0_set16(obj, HOP_LANDS, 1);
                }
            } else if (d > 0 && d < near && obj->b.vx > 0) {
                w0_set16(obj, HOP_LANDS, 1);
            }
            w0_set16(obj, HOP_LANDS, (int16_t)(w0_s16(obj, HOP_LANDS) + 1));
        }
    }
    if ((int8_t)obj->b.work0[HOP_MARE] == sp->mare && w0_s16(obj, HOP_LANDS) == 2) {
        /* PRG2P 0x060BD5FC: turn round. */
        w0_set16(obj, HOP_LANDS, 0);
        obj->b.vx = -obj->b.vx;
        obj->b.draw_flags ^= 0x40u;
    }
}

/* PRG2P 0x060BD654: NiGHTS is within ahead (whole units) along the course,
 * coming toward it, and within dy units of its height. */
static int hopper_sees_player(const struct stage_play *sp, const struct obj_node *obj,
                              int32_t ahead, int32_t dy)
{
    const struct obj_node *pl = sp->pl_obj;
    int32_t d = path_dist(&sp->path, obj->b.course, obj->b.course_pos,
                          pl->b.course, pl->b.course_pos);
    ahead <<= 16;
    if (pl->b.vx > 0) {
        if (d > 0 || -ahead > d) {
            return 0;
        }
    } else if (d <= 0 || ahead <= d) {
        return 0;
    }
    if (obj->b.y > pl->b.y) {
        return pl->b.y >= obj->b.y - dy;
    }
    return obj->b.y + dy > pl->b.y;
}

/* PRG2P 0x060BD60E: hop toward NiGHTS. */
static void hopper_face_player(struct stage_play *sp, struct obj_node *obj)
{
    const struct obj_node *pl = sp->pl_obj;
    int32_t d = path_dist(&sp->path, obj->b.course, obj->b.course_pos,
                          pl->b.course, pl->b.course_pos);
    int32_t was = obj->b.vx;
    obj->b.vx = (d > 0) ? -0x00036000 : 0x00036000;
    if ((d > 0) != (was > 0)) {
        obj->b.draw_flags ^= 0x40u;
    }
}

/* PRG2P 0x060BD766, 0x060BD818. The projectile follows the course
 * for 150 ticks. Use the common hurt sequence until the snow trap is ported. */
static void snowball_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    if (!sp->gs.freeze) {
        if (!--b->work0[8] || sp->hopper_calm) {
            obj_free(sys, obj);
            return;
        }
        b->course_pos += b->vx;
        path_place_obj(&sp->path, obj);
        if (stage_obj_near_player(sp, b->x, b->y, b->z, 15 << 16) >= 0) {
            if (!sp->pl.dash_timer) stage_enemy_hit(sp);
            obj_free(sys, obj);
            return;
        }
        spr_anim_step(sp, obj, 0x060BBC2Cu);
    }
    if (sp->gs.draw_pass) draw_billboard(sp, b, 0);
}

/* PRG2P 0x060BD414 and 0x060BD6DA. Each volley has five flakes with
 * independent position offsets. Keep drawing RNG in the SH-2 order. */
static void hopper_throw(struct stage_play *sp, struct obj_node *obj)
{
    struct obj_body *b = &obj->b;
    if ((uint32_t)sp->pl_obj->b.work64 >> 24) {
        b->work0[HOP_TIMER] = 1;
    } else {
        b->course_pos += b->vx;
        path_place_obj(&sp->path, obj);
        hopper_clamp(sp, obj);
        if (b->work0[HOP_TIMER] == 90) {
            sfx_play(3, 3, 14);
            for (int i = 0; i < 5; ++i) {
                int failed;
                struct obj_node *flake = obj_alloc(&sp->gs.objs, OBJ_LIST_EFFECT, &failed);
                if (failed) break;
                struct obj_body *f = &flake->b;
                flake->handler = snowball_handler;
                flake->handler_id = 0x060BD766;
                f->course = b->course;
                w0_set16(flake, 2, 1 + (stage_random(sp) & 15));
                f->course_pos = b->course_pos + (int32_t)(stage_random(sp) & 0x50000) - 0x28000;
                f->y = b->y + (int32_t)(stage_random(sp) & 0x50000) - 0x28000;
                stage_random(sp);
                f->vx = -b->vx;
                f->work0[8] = 150;
                f->gfx = 0x060BA704;
                f->rot_x = 0x200;
                f->gouraud = 0x1B04;
            }
        }
    }
    if (!--b->work0[HOP_TIMER]) {
        b->work0[HOP_STATE] = b->work0[HOP_THROWN] = 0;
        b->vx = b->vx > 0 ? -0x24000 : 0x24000;
        b->anim_index = b->anim_timer = 0;
        w0_set16(obj, HOP_LANDS, 0);
    }
}

static void hopper_knocked_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    /* 0x0603C79C: tumbles away after a dash and lands stunned. It never
     * touches NiGHTS again; not ported. */
    (void)sys;
    (void)obj;
    (void)user;
}

static void hopper_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    int8_t mare = (int8_t)obj->b.work0[HOP_MARE];
    if (sp->mare != mare) {
        if (sp->mare > mare) {
            obj_free(sys, obj);   /* and its drawing slot (0x06035FE4) */
        }
        return;
    }
    /* The spawner only ever marks a slot -1, so this never fires. */
    if (obj->spawn_slot != 0u && sp->spawn.slots[obj->spawn_slot - 1u].state == -128) {
        sp->spawn.slots[obj->spawn_slot - 1u].state = 1;
        obj_free(sys, obj);
        return;
    }
    const struct obj_node *pl = sp->pl_obj;
    if (sq_hi(obj->b.x - pl->b.x) >= 0x10000 ||
        sq_hi(obj->b.x - pl->b.x) + sq_hi(obj->b.z - pl->b.z) >= 0x10000) {
        return;   /* NiGHTS is over 256 units away */
    }
    if (sp->gs.freeze != 0) {
        goto draw;
    }
    if (sp->hopper_calm != 1u) {
        if ((int8_t)obj->b.work0[HOP_STATE] == -34) {
            goto draw;   /* live flight handles the spin after the object pass */
        }
        if (stage_paraloop_hit(sp, obj, 20) >= 0) {
            /* Caught in a paraloop (0x0603C4C4). */
            obj->b.draw_flags = 0;
            sp->pl.flags &= (uint8_t)~PLAYER_INPUT_LOCK;
            obj->b.work0[HOP_STATE] = (uint8_t)-34;
            obj->b.anim_timer = 0;
            obj->b.anim_index = 0;
            obj->b.rot_x = 0x0100;
            goto draw;
        }
        if (obj->b.draw_flags & 4u) {
            if (sp->live.status) return;  /* live defeat moves it to the effect list */
            /* Dashed into (0x0603C724): flies off at 3/4 of the push. */
            obj->b.gouraud = 0x1B02;
            obj->b.work0[HOP_STATE] = 0xFF;
            obj->b.anim_index = 0;
            obj->b.anim_timer = 0;
            obj->b.draw_flags &= 0xB9u;
            obj->b.vx = (obj->b.vx >> 1) + (obj->b.vx >> 2);
            obj->b.vy = (obj->b.vy >> 1) + (obj->b.vy >> 2);
            obj->b.work0[12] = (uint8_t)((uint32_t)obj->b.vx >> 24);
            obj->b.work0[11] = 60;
            obj->b.work64 = 0x060BA6B8;   /* its sprite scripts */
            obj->b.work68 = 0x060BA68C;
            obj->handler = hopper_knocked_handler;
            obj->handler_id = 0x0603C79Cu;
            return;
        }
        if (obj->b.draw_flags & 2u) {
            obj->b.work0[HOP_STATE] = 0xFE;   /* held by NiGHTS */
            goto offer;
        }
    }
    if ((int8_t)obj->b.work0[HOP_STATE] < 0) {
        obj->b.work0[HOP_STATE] = 0;
        obj->b.anim_timer = 0;
        obj->b.anim_index = 0;
        w0_set16(obj, HOP_LANDS, 0);
    }
    if (sp->live.status && !obj->b.work0[HOP_STATE])
        spr_anim_step(sp, obj, 0x060BA608);
    switch ((int8_t)obj->b.work0[HOP_STATE]) {
    case 0:
        hopper_hop(sp, obj);
        if (hopper_sees_player(sp, obj, 300, 9 << 16) &&
            ((uint32_t)pl->b.work64 >> 24) == 0u && sp->hopper_calm != 1u) {
            obj->b.work0[HOP_STATE] = 1;
            obj->b.anim_timer = 0;
            obj->b.anim_index = 0;
            w0_set16(obj, HOP_LANDS, 0);
        }
        break;
    case 1:
        if (((uint32_t)pl->b.work64 >> 24) != 0u || sp->hopper_calm == 1u ||
            sp->pl.mode == PLAYER_MODE_HOLD || sp->pl.mode == 20u /* func_06022D38 */) {
            obj->b.work0[HOP_STATE] = 0;
        } else {
            obj->b.work0[HOP_THROWN] = 1;
            obj->b.work0[HOP_TIMER] = 90;
            obj->b.work0[HOP_STATE] = 2;
            hopper_face_player(sp, obj);
        }
        obj->b.anim_timer = 0;
        obj->b.anim_index = 0;
        w0_set16(obj, HOP_LANDS, 0);
        break;
    default:
        if (sp->live.status) hopper_throw(sp, obj);
        break;
    }
offer:
    touch_add(&sp->touch, obj, 40, 0x100u);
draw:
    if (sp->gs.draw_pass != 0u) {
        path_place_obj(&sp->path, obj);
    }
}

/* PRG2P 0x060BD020: the hopping snowman's init. */
static void hopper_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    sp->hopper_calm = 0;
    obj->b.gfx = 0x060B8510u;
    obj->b.rot_x = 0x0100;
    obj->b.work0[HOP_STATE] = 0;
    obj->b.anim_timer = 0;
    obj->b.anim_index = 0;
    obj->b.work0[HOP_MARE] = (uint8_t)((uint32_t)(int32_t)obj->b.rot_z >> 12);
    obj->b.vy = (int32_t)0xFFEE0000;
    obj->b.vx = -0x00024000;
    w0_set16(obj, HOP_LANDS, 0);
    obj->b.work0[HOP_AIRBORNE] = 0;
    obj->b.work0[HOP_THROWN] = 0;
    obj->b.work0[HOP_TIMER] = 0;
    obj->b.work0[HOP_DELAY] = 4;
    obj->b.vz = 0;
    /* 0x0603CE70: a drawing slot for its shading. */
    obj->handler = hopper_handler;
    obj->handler_id = 0x060BD0A0u;
}

/* ---- Ocean (stage 6): the launcher (PRG4P 0x060B0C58 / 0x060B0C7C) ----
 * Touching it sends NiGHTS dashing away from it, along the course, and
 * throws the child up. obj+0 holds its radius, 16.16; obj+15 (anim_timer)
 * its state: 0 waiting, 1 NiGHTS still inside. */

static void launcher_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj) || sp->gs.freeze != 0) {
        return;
    }
    int32_t radius = rd_w0_i32(obj, 0);
    int near = stage_obj_near_player(sp, obj->b.x, obj->b.y, obj->b.z, radius) >= 0;
    if (obj->b.anim_timer != 0u) {
        /* PRG4P 0x060B0E88: ready again once NiGHTS has left. */
        if (!near) {
            obj->b.anim_timer = 0;
            sfx_play(3, 3, 5);  /* PRG4P 0x060B0EA8 */
        }
        return;
    }
    if (!near) {
        return;
    }
    struct obj_node *pl = sp->pl_obj;
    if (pl->b.work0[6] != 0u) {
        /* The child (PRG4P 0x060B0D3E). */
        if (((uint32_t)pl->b.work64 >> 24) != 0u) {
            return;
        }
        if (sp->pl.trick == 3u) {
            obj->b.anim_timer = 1;   /* func_060243A8 skips the child */
            return;
        }
        sp->pl.anim.motion_req = 0xAE;
        sp->pl.anim.motion_cur = 0;
        sp->pl.motion_wait = 0x9E;
        sp->pl.flags = PLAYER_INPUT_LOCK;
        sp->pl.held = 0;
        sp->pl.trig = 0;
        sp->pl.action = -127;
        if (sp->pl.thrust >= 0) {
            sp->pl.thrust = -0x00020000;
            pl->b.vy = -0x00050000;
        }
        int16_t a = math_atan2(pl->b.x - obj->b.x, pl->b.z - obj->b.z);
        pl->b.rot_y = (int16_t)-(int16_t)((uint16_t)a + 0x8000u);
        return;
    }
    /* NiGHTS (PRG4P 0x060B0DE0): turned to face away from the launcher;
     * only a near-straight approach launches, unless rot_x is set. */
    int32_t d = path_dist(&sp->path, obj->b.course, obj->b.course_pos,
                          pl->b.course, pl->b.course_pos);
    uint16_t away = (uint16_t)math_atan2(obj->b.y - pl->b.y, -d);
    int16_t off = (int16_t)(0x8000u + away - (uint16_t)w0_s16(pl, 4));
    if (off < 0) {
        off = (int16_t)-off;
    }
    if (obj->b.rot_x == 0 && off >= 0x1800) {
        w0_set16(pl, 4, (int16_t)(away + 0x8000u));
        return;
    }
    obj->b.anim_timer = 1;
    player_launch(&sp->pl, pl, (int16_t)(0x8000u + away), 0x00040000);
    sfx_play(3, 3, 5);          /* PRG4P 0x060B0E48 */
}

/* PRG4P 0x060B0C58: the launcher's init. */
static void launcher_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    int32_t r = (int32_t)w0_s16(obj, 4) << 8;
    wr_w0_i32(obj, 4, r);
    wr_w0_i32(obj, 0, (int32_t)(((int64_t)r * 0x01000000) >> 16));
    obj->handler = launcher_handler;
    obj->handler_id = 0x060B0C7Cu;
}

/* func_06043DB2: bounce NiGHTS off a solid model's face (called with r0/r14
 * from solid_collide). */
static void nights_solid_bounce(struct stage_play *sp, struct obj_node *obj,
                                int r, int hit)
{
    struct obj_node *pl = sp->pl_obj;
    if (r < 0) {
        obj->b.vx = pl->b.course_pos;
        obj->b.vy = pl->b.y;
        return;
    }
    int16_t ang;
    if (hit & 6) {
        if ((hit & 2) == 0 && (uint16_t)(pl->b.rot_z + 0x4000) <= 0x8000u) {
            /* 0x06043DEA: ceiling/floor glance, restore previous pos only. */
            pl->b.y = obj->b.vy;
            pl->b.course_pos = obj->b.vx;
            return;
        }
        ang = (int16_t)(-w0_s16(pl, 4) + 0x8000);
    } else {
        ang = (int16_t)(-w0_s16(pl, 4));
    }
    w0_set16(pl, 4, ang);
    pl->b.rot_z = ang;
    sp->pl.inertia_ang = ang;
    sp->pl.pitch_ang = ang;
    pl->b.y = obj->b.vy;
    pl->b.course_pos = obj->b.vx;
}

/* 06043CF8, 06043E24 and 060443B8 share the same shape and bounce
 * routines. The overlay chooses unit or placement scale. Bit patterns in
 * rot_x are collision switches, not pitch angles, for these props. */
static void prop_contact(struct stage_play *sp, struct obj_node *o, uint32_t shape,
                         int32_t scale, int force)
{
    struct obj_body *b = &o->b;
    if (sp->pl_obj->b.work0[6]) {
        solid_collide(sp, o, shape, scale, b->x, b->y, b->z, 4, b->rot_y, b->rot_z, NULL);
    } else if (force || b->rot_x) {
        int hit = 0;
        int r = solid_collide(sp, o, shape, scale, b->x, b->y, b->z,
                              4, b->rot_y, b->rot_z, &hit);
        nights_solid_bounce(sp, o, r, hit);
    }
}

static void solid_scaled_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (!spawn_check_despawn(&sp->spawn, sys, obj))
        prop_contact(sp, obj, rd_w0_i32(obj, 8), w0_s16(obj, 4)*256, 0);
}

static void solid_unit_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (!spawn_check_despawn(&sp->spawn, sys, obj))
        prop_contact(sp, obj, rd_w0_i32(obj, 8), 65536, 0);
}

static void floating_prop_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj)) return;
    prop_contact(sp, obj, rd_w0_i32(obj, 8), 65536, 0);
    /* 06044484 advances on non-draw ticks. The sine is 2.14, so the
     * high word of the result moves by a quarter of the frame field. */
    if (!sp->gs.draw_pass) {
        int32_t sn, cs;
        w0_set16(obj, 0, w0_s16(obj, 0) + 0x200);
        math_sincos(w0_s16(obj, 0), &sn, &cs);
        obj->b.y = obj->b.work64 + sn * obj->b.frame;
    }
}

/* PRG6P B4D2 / B518. The two sets of rails sit on different vertical
 * grids. Their shape tables use the same yaw and centre as the mesh. */
static void canyon_rail_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj)) return;
    int32_t dy = obj->b.y - sp->pl_obj->b.y;
    if (dy <= -0x02000000 || dy >= 0x02000000) return;
    prop_contact(sp, obj, rd_w0_i32(obj, 8), 65536, 1);
}

/* Bind the original PRG shape tables once per spawn. Preserve the
 * placement ID for live_scenery, including IDs reused by another PRG. */
static int bind_solid_prop(struct stage_play *sp, struct obj_node *o)
{
    if (o->handler_id < PRG_OVERLAY_BASE) return 0;
    struct live_prop p = live_prop_for(sp->gs.stage, o->handler_id);
    if (!p.shape) return 0;
    obj_handler_fn handler = (p.flags & PROP_SCALED) ? solid_scaled_handler : solid_unit_handler;
    if (sp->gs.stage == 4 && p.init == 0xD75E) o->b.rot_z = 0;
    if (p.flags & PROP_RAIL) {
        if (p.init < 0xB504) {
            o->b.rot_y = ((p.init - 0xB4BE)/8) * 0x5555;
            o->b.y = ((o->b.y - 0x17A00000u) & 0xFF000000u) + 0x17A00000u;
        } else {
            o->b.rot_y = p.init == 0xB504 ? 0x9555 : p.init == 0xB50C ? 0xEAAA : 0x4000;
            o->b.y = ((o->b.y - 0x17A00000u) & 0xFF800000u) + 0x17A80000u;
        }
        handler = canyon_rail_handler;
    } else if (p.flags & PROP_FLOATING) {
        o->b.frame = w0_s16(o, 2) >> 1;
        w0_set16(o, 0, 0);
        o->b.work64 = o->b.y;
        handler = floating_prop_handler;
    }
    wr_w0_i32(o, 8, PRG_OVERLAY_BASE + p.shape);
    o->b.vx = sp->pl_obj->b.course_pos;
    o->b.vy = sp->pl_obj->b.y;
    o->handler = handler;
    return 1;
}

static void rubber_cannon_handler(struct obj_sys *sys, struct obj_node *obj, void *user);

/* PRG5P uses the same 06041D08 key tables for several deformable props.
 * Each step is 16.16. Draw ticks reuse the most recently computed pose. */
static int museum_step(const struct stage_play *sp, struct obj_body *b, uint32_t track)
{
    if (sp->gs.draw_pass) return 0;
    const uint8_t *header = stage_mem(sp, track, 4);
    if (!header || be32(header) < 2) return 1;
    unsigned last = be32(header) - 1;
    if ((b->gfx >> 16) >= last) return 1;
    const uint8_t *step = stage_mem(sp, track + 8 + (b->gfx >> 16)*8, 4);
    if (!step) return 1;
    b->gfx += be32(step);
    return (b->gfx >> 16) >= last;
}

/* PRG5P E19A..E342. Pull into the mouth, swivel and close the jaw,
 * then fire after 20 ticks. Only the pull and swivel run at half rate. */
static void cannon_capture_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    if (sp->gs.freeze) return;
    if (obj->handler_id == CANNON_WAIT && !--b->anim_timer) {
        sfx_play(2, 3, 16);
        player_dash_launch(&sp->pl, sp->pl_obj, obj, 0x200000);
        sp->pl.flags &= (uint8_t)~PLAYER_MOVE_LOCK;
        obj->handler_id = CANNON_FIRE;
    }
    if (obj->handler_id == CANNON_FIRE) {
        if (museum_step(sp, b, CANNON_TRACK)) {
            obj->handler_id = CANNON_IDLE;
            obj->handler = rubber_cannon_handler;
        }
        return;
    }
    pl->vx = 0;
    pl->vy = -10 * 65536;
    if (sp->gs.draw_pass) return;
    if (obj->handler_id == CANNON_PULL) {
        b->vz += 0x8000;
        b->work64 += 65536;
        pl->course_pos += b->vz;
        pl->y += b->work64;
        int aligned = pl->course_pos > b->course_pos;
        int inside = pl->y > b->work68;
        if (aligned) pl->course_pos = b->course_pos;
        if (inside) pl->y = b->work68;
        if (aligned && inside) obj->handler_id = CANNON_TURN;
    } else if (obj->handler_id == CANNON_TURN) {
        if (b->frame) b->frame += 0x400;
        int yaw = w0_s16(obj, 2) - 0x400;
        w0_set16(obj, 2, yaw);
        if (!yaw) obj->handler_id = CANNON_WAIT;
    }
}

/* DFA0 / DFE8. The capture wedge is measured in course distance and
 * height relative to the mouth, independently of the solid base. */
static void rubber_cannon_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj)) return;
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    if (sp->live.status && !sp->gs.freeze && sp->pl.mode == PLAYER_MODE_FLIGHT &&
        !(sp->pl.flags & PLAYER_MOVE_LOCK)) {
        int32_t d = path_dist(&sp->path, b->course, b->course_pos, pl->course, pl->course_pos);
        int16_t angle = math_atan2(b->work68 - pl->y, d);
        if (angle > -0x2000 && angle <= 0) {
            sp->pl.flags |= PLAYER_MOVE_LOCK;
            b->anim_timer = 20;
            b->vz = pl->vx;
            b->work64 = pl->vy;
            b->work68 += 40 * 65536;
            b->gfx = 0;
            obj->handler = cannon_capture_handler;
            obj->handler_id = CANNON_PULL;
        }
    }
    int hit = 0;
    int r = solid_collide(sp, obj, 0x060BE384u, 0x1A000, b->x, b->y, b->z,
                          4, b->rot_y + w0_s16(obj, 2), 0, pl->work0[6] ? NULL : &hit);
    if (!pl->work0[6]) nights_solid_bounce(sp, obj, r, hit);
}

static void rubber_cannon_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    w0_set16(obj, 2, 0x4000);
    obj->b.rot_x = -0x1000;
    obj->b.rot_z = -0x3000;
    if (sp->live.status) {
        obj->b.frame = -0x3000;
        obj->b.work68 = obj->b.y - 96 * 65536;
        obj->b.vx = sp->pl_obj->b.course_pos;
        obj->b.vy = sp->pl_obj->b.y;
    }
    obj->handler = rubber_cannon_handler;
    obj->handler_id = CANNON_IDLE;
}

/* PRG5P DF04. The push survives the end of the mesh animation. */
static void museum_push_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (!(sp->pl.flags & PLAYER_MOVE_LOCK)) sp->pl_obj->b.course_pos += obj->b.vx;
    obj->b.vx -= 2 * 65536;
    if (obj->b.vx <= 0) obj_free(sys, obj);
}

/* DCE4 / DE46 / DE82. The two halves compress around the player for
 * twelve ticks before releasing them with a decaying forward impulse. */
static void museum_gate_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b, *pl = &sp->pl_obj->b;
    if (sp->gs.freeze) return;
    if (obj->handler_id == GATE_IDLE) {
        if (spawn_check_despawn(&sp->spawn, sys, obj) || (sp->pl.flags & PLAYER_MOVE_LOCK)) return;
        int32_t d = b->course_pos - pl->course_pos;
        if ((d <= 0 || d > 8 * 65536) &&
            solid_collide(sp, obj, 0x060BDF84, 65536, b->x, b->y, b->z, 4, b->rot_y, 0, NULL) < 0)
            return;
        sp->pl.flags |= PLAYER_MOVE_LOCK;
        b->anim_timer = 12;
        b->gfx = 0;
        obj->handler_id = GATE_HOLD;
        sfx_play(2, 3, 17);
        return;
    }
    if (obj->handler_id == GATE_HOLD && !--b->anim_timer) {
        sp->pl.flags &= (uint8_t)~PLAYER_MOVE_LOCK;
        if (!sp->pl.dash) sp->pl.anim.motion_req = 55;
        int failed;
        struct obj_node *push = obj_alloc(sys, OBJ_LIST_EFFECT, &failed);
        if (!failed) {
            push->handler = museum_push_handler;
            push->handler_id = 0x060BDF0E;
            push->b.vx = 32 * 65536;
        }
        obj->handler_id = GATE_RELEASE;
    }
    if (museum_step(sp, b, GATE_TRACK)) obj->handler_id = GATE_IDLE;
}

/* PRG5P 0x060BE86C / 0x060BE888 / 0x060BE8A4 / 0x060BE8C0 / 0x060BE8F6 ->
 * 0x06043CD4: Rubber scaled solid platforms. */
static void rubber_solid_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    uint32_t tbl = (obj->handler_id == 0x060BE8F6u) ? 0x060BE914u : 0x060BE8DCu;
    wr_w0_i32(obj, 8, (int32_t)tbl);
    obj->handler = solid_scaled_handler;
    obj->handler_id = 0x06043E0Cu;
}

/* ---- Rubber (stage 8): spring cushion (PRG5P 0x060BD1E4 / 0x060BD200) ---- */
static void rubber_spring_handler(struct obj_sys *sys, struct obj_node *obj, void *user);

/* PRG5P 0x060BD498: spring morphing back to rest after a bounce. */
static void rubber_spring_morph_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    int hit = 0;
    int r = solid_collide(sp, obj, 0x060BD5A8u, 0x00010000,
                          obj->b.x, obj->b.y, obj->b.z, 4, 0, 0, &hit);
    if (sp->live.status && !sp->pl_obj->b.work0[6])
        nights_solid_bounce(sp, obj, r, hit);
    if (sp->gs.draw_pass != 0u) {
        return;
    }
    uint32_t idx = (uint32_t)obj->b.gfx >> 16;
    int32_t step = (idx < 3u) ? 0x3333 : (idx == 3u ? 0x5555 : 0);
    obj->b.gfx = (uint32_t)((int32_t)obj->b.gfx + step);
    if ((int32_t)obj->b.gfx >= 0x00040000) {
        obj->handler = rubber_spring_handler;
        obj->handler_id = 0x060BD200u;
    }
}

/* PRG5P 0x060BD428: 10-tick hold on top of the spring, then launch. */
static void rubber_spring_launch_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    uint16_t t = (uint16_t)(w0_s16(obj, 0) - 1);
    w0_set16(obj, 0, (int16_t)t);
    if (t != 0u) {
        rubber_spring_morph_handler(sys, obj, user);
        return;
    }
    sp->pl.flags &= (uint8_t)~PLAYER_MOVE_LOCK;
    struct obj_node *pl = sp->pl_obj;
    if (pl->b.work0[6] != 0u) {
        /* Child launch (0x060BD446). */
        sp->pl.action = -127;
        pl->b.draw_flags &= (uint8_t)~8u;
        pl->b.vy = (int32_t)0xFFF90000;
        sp->pl.thrust += 0x00030000;
        sp->pl.anim.motion_req = 0x0081;
        sp->pl.dash = 0;
        sp->pl.jump_kind = 4;
    } else {
        /* NiGHTS launch (0x060BD402 / 0x060BD480). */
        int16_t rz = obj->b.rot_z;
        pl->b.rot_z = rz;
        w0_set16(pl, 4, rz);
        sp->pl.inertia_ang = rz;
        sp->pl.pitch_ang = rz;
        pl->b.vx = 0;
        pl->b.vy = 0;
        sp->pl.inertia += 0x00090000;
        obj->handler = rubber_spring_morph_handler;
        obj->handler_id = 0x060BD498u;
    }
    rubber_spring_morph_handler(sys, obj, user);
}

/* PRG5P 0x060BD200: spring cushion at rest. */
static void rubber_spring_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj)) {
        return;
    }
    int hit = 0;
    int r = solid_collide(sp, obj, 0x060BD5A8u, 0x00010000,
                          obj->b.x, obj->b.y, obj->b.z, 4, 0, 0, &hit);
    struct obj_node *pl = sp->pl_obj;
    if (r >= 0) {
        if (sp->live.status) obj->b.work0[8] = r == 1 && !(hit & 4);
        if (hit & 4) {
            /* Top face hit (0x060BD32C). */
            sp->pl.flags |= PLAYER_MOVE_LOCK;
            w0_set16(obj, 0, 10);
            obj->handler = rubber_spring_launch_handler;
            obj->handler_id = 0x060BD428u;
            sfx_play(3, 3, 8);          /* PRG5P 0x060BD35A */
            obj->b.gfx = 0;
            return;
        }
        if (r == 1) {
            if (pl->b.work0[6] == 0u) { /* 0x060BD3B2 */
                sp->pl.inertia_ang = (int16_t)(sp->pl.inertia_ang + 0x8000);
                sp->pl.inertia = 0x00080000;
                obj->handler = rubber_spring_morph_handler;
                obj->handler_id = 0x060BD498u;
                sfx_play(3, 3, 8);      /* PRG5P 0x060BD35A */
                obj->b.gfx = 0;
            }
            return;
        }
        if (pl->b.work0[6] == 0u) {     /* side hit by NiGHTS, 0x060BD2E2 */
            obj->handler = rubber_spring_morph_handler;
            obj->handler_id = 0x060BD498u;
            w0_set16(pl, 4, (int16_t)(-w0_s16(pl, 4) + 0x8000));
            pl->b.rot_z = (int16_t)(-pl->b.rot_z + 0x8000);
            sp->pl.inertia_ang = (int16_t)(-sp->pl.inertia_ang + 0x8000);
            sp->pl.pitch_ang = (int16_t)(-sp->pl.pitch_ang + 0x8000);
            pl->b.y = obj->b.vy;
            pl->b.course_pos = obj->b.vx;
            sfx_play(3, 3, 8);          /* PRG5P 0x060BD35A */
            obj->b.gfx = 0;
        }
        return;
    }
    obj->b.vx = pl->b.course_pos;
    obj->b.vy = pl->b.y;
}

/* PRG5P 0x060BD1E4: spring cushion init. */
static void rubber_spring_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    w0_set16(obj, 0, 0);
    obj->b.gfx = 0;
    obj->handler = rubber_spring_handler;
    obj->handler_id = 0x060BD200u;
}

/* ---- Magnet (stage 10): body-turn manager & magnet objects (PRG6P) ---- */

/* PRG6P 0x060BC51C / 0x060BC5B4: ease obj->rot_x 1/8 toward target,
 * writing (next - pl->rot_z) >> 1 into player r13+20 (body_turn). */
static int magnet_ease_angle(struct obj_node *obj, const struct obj_node *pl,
                             struct player_state *ps, int16_t tgt16)
{
    int32_t cur = obj->b.rot_x;
    int32_t tgt = tgt16;
    int32_t diff = tgt - cur;
    if (diff < 0) {
        diff = -diff;
    }
    if (diff > 0x8000) {
        tgt = (uint16_t)tgt;
        cur = (uint16_t)cur;
    }
    int32_t next = ((int32_t)(int16_t)cur * 7 + tgt) >> 3;
    obj->b.rot_x = (int16_t)next;
    int32_t rem = tgt - next;
    if (rem <= 0) {
        rem = -rem;
    }
    ps->body_turn = (int16_t)((next - (int32_t)pl->b.rot_z) >> 1);
    return rem <= 0x400;
}

/* PRG6P 0x060BC4E4: Magnet manager on obj_list_effect. */
static void magnet_mgr_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (sp->mare == 2) {
        obj_free(sys, obj);
        return;
    }
    const struct obj_node *pl = sp->pl_obj;
    switch (sp->mag.state) {
    case 0: /* 0x060BC50C: idle */
        obj->b.rot_x = (int16_t)(pl->b.rot_z + sp->pl.body_turn);
        break;
    case 1: /* 0x060BC51C: turning toward magnet target */
        if (magnet_ease_angle(obj, pl, &sp->pl, sp->mag.target)) {
            sp->mag.state = 2; /* 0x060BC580 */
        }
        break;
    case 2: /* 0x060BC580: holding */
        sp->pl.body_turn = (int16_t)(((int32_t)obj->b.rot_x - (int32_t)pl->b.rot_z) >> 1);
        if (--sp->mag.timer < 0) {
            sp->mag.state = 3; /* 0x060BC5B4 */
            sp->mag.timer = 0;
        }
        break;
    case 3: /* 0x060BC5B4: returning to pl->rot_z */
        if (magnet_ease_angle(obj, pl, &sp->pl, pl->b.rot_z)) {
            sp->mag.state = 0; /* 0x060BC50C */
        }
        break;
    }
}

/* PRG6P 0x060BBB90[0..7]: rotate (course_delta, dy) into magnet-local space. */
static void magnet_local(uint8_t dir, int32_t *io_x, int32_t *io_y)
{
    int32_t x = *io_x, y = *io_y, t;
    switch (dir & 7u) {
    case 0: /* 0x060BC16E */
        y += (int32_t)0xFF920000;
        break;
    case 1: /* 0x060BC1A8 */
        t = fxmul(0xB504, x - y);
        y = fxmul(0xB504, x + y) + (int32_t)0xFF880000;
        x = t;
        break;
    case 2: /* 0x060BC188 */
        t = x;
        x = -y;
        y = t + (int32_t)0xFF810000;
        break;
    case 3: /* 0x060BC1D4 */
        y = -y;
        t = fxmul(0xB504, x - y);
        y = fxmul(0xB504, x + y) + (int32_t)0xFF880000;
        x = -t;
        break;
    case 4: /* 0x060BC178 */
        y = -(y + 0x007B0000);
        x = -x;
        break;
    case 5: /* 0x060BC200 */
        t = fxmul(0xB504, x - y);
        y = -fxmul(0xB504, x + y) + (int32_t)0xFF880000;
        x = -t;
        break;
    case 6: /* 0x060BC198 */
        t = x;
        x = y;
        y = -t + (int32_t)0xFF810000;
        break;
    case 7: /* 0x060BC22C */
        x = -x;
        t = fxmul(0xB504, x - y);
        y = fxmul(0xB504, x + y) + (int32_t)0xFF880000;
        x = -t;
        break;
    }
    *io_x = x;
    *io_y = y;
}

/* PRG6P 0x060BBC14: Magnet stage object (attracts same polarity, repels opposite). */
static void magnet_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (obj->b.work0[0] == 0u && spawn_check_despawn(&sp->spawn, sys, obj)) {
        return;
    }
    struct obj_node *pl = sp->pl_obj;
    if (pl->b.work0[6] != 0u) {
        /* Child branch (0x060BC134): solid model only. */
        solid_collide(sp, obj, (uint32_t)obj->b.vz, 0x00010000,
                      obj->b.x, obj->b.y, obj->b.z, 4,
                      obj->b.rot_y, obj->b.rot_z, NULL);
        return;
    }
    uint8_t m = obj->b.work0[12];
    if (m != (uint8_t)sp->mare && !(m == 4u && (sp->mare == 1 || sp->mare == 3))) {
        return;
    }

    int32_t r14 = obj->b.y - pl->b.y;
    int32_t r13 = path_dist(&sp->path, obj->b.course, obj->b.course_pos,
                            pl->b.course, pl->b.course_pos);
    magnet_local(obj->b.work0[8], &r13, &r14);

    if (r14 > 0 && r14 <= 0x012C0000 &&
        r13 <= 0x00500000 && r13 >= -0x00500000) {
        sp->pl.vel_extra = 0;
        sp->pl.grav_y = 0;
        int far;
        if (obj->b.work0[1] != sp->mag.polarity) {
            /* Repel (0x060BBD1A). */
            far = (r14 > 0x00140000);
            int push_away = 0;
            if (sp->mag.state != 2u) {
                sp->mag.state = 1u;
                sp->mag.target = (int16_t)(-obj->b.rot_z + 0x8000);
                push_away = 1;
            } else {
                sp->mag.timer = 5;
                int16_t rz = obj->b.rot_z;
                int16_t pa = w0_s16(pl, 4);
                int in_cone;
                if (rz == (int16_t)0x8000) {
                    in_cone = (pa > (int16_t)0xD556 && (int32_t)pa <= 0x2AAA);
                } else {
                    int32_t lo = (uint16_t)(-rz + 0x8000 - 0x2AAA);
                    int32_t upa = (uint16_t)pa;
                    in_cone = (upa > lo && upa <= lo + 0x5554);
                }
                if (in_cone && sp->pl.thrust > 0x00025000) {
                    push_away = 1;
                } else {
                    if (obj->b.work0[13] != 1u) {
                        int16_t nr = (int16_t)(-obj->b.rot_z);
                        w0_set16(pl, 4, nr);
                        sp->pl.inertia_ang = nr;
                        sp->pl.pitch_ang = nr;
                        pl->b.vy = -pl->b.vy;
                        sp->pl.inertia = (int32_t)((uint32_t)(0x012C0000 - r14) >> 3);
                        obj->b.work0[13] = 1u;
                    }
                    r13 = 0;
                    r14 = 0;
                }
            }
            if (push_away) {
                obj->b.work0[13] = 2u;
                r13 = 0;
                r14 = -(0x00083400 - fxmul(0x700, r14));
            }
        } else {
            /* Attract (0x060BBDF4). */
            sp->mag.target = (int16_t)(-obj->b.rot_z);
            sp->mag.state = 1u;
            r13 = fxmul(0x800, r13);
            int32_t r4 = fxmul(0x800, 0x005C0000);
            if (r13 < 0) {
                r4 = -r4;
            }
            r4 -= r13;
            if (r4 > r13) {
                r13 = r4;
            }
            r13 = -r13;
            far = (r14 > 0x00140000);
            r14 = fxmul(0x1000, r14);
            int32_t r3 = fxmul(0x1000, 0x01901000) - r14;
            if (r3 > 0x00038000) {
                r3 = 0x00038000;
            }
            r14 = r3;
        }
        if (!far) {
            obj->b.work0[0] = 1u;
        }
        int32_t s, c;
        math_sincos(obj->b.rot_z, &s, &c);
        s <<= 2;
        c <<= 2;
        sp->push_vy = fxmul(c, r14) + fxmul(s, r13);
        sp->push_vx = fxmul(c, r13) + fxmul(-s, r14);
    } else {
        obj->b.work0[13] = 0u;
    }

    /* Solid collision (0x060BBEA8..0x060BBF3E). */
    int hit = 0;
    int r = solid_collide(sp, obj, (uint32_t)obj->b.vz, 0x00010000,
                          obj->b.x, obj->b.y, obj->b.z, 4,
                          obj->b.rot_y, obj->b.rot_z, &hit);
    if (r >= 0) {
        if (hit & 1) {
            int16_t nr = (int16_t)(-obj->b.rot_z);
            w0_set16(pl, 4, nr);
            pl->b.rot_z = nr;
            sp->pl.inertia_ang = nr;
            sp->pl.pitch_ang = nr;
            if ((nr & 0x7FFF) == 0) {
                pl->b.course_pos = obj->b.vx;
            } else {
                pl->b.y = obj->b.vy;
            }
        } else if ((obj->b.rot_z & 0x7FFF) != 0) {
            pl->b.course_pos = obj->b.vx;
        }
    }
    obj->b.vx = pl->b.course_pos;
    obj->b.vy = pl->b.y;

    if (sp->gs.draw_pass == 0u && obj->b.work0[0] != 0u) {
        int16_t t = (int16_t)(w0_s16(obj, 2) + 1);
        if (t == 60) {
            sfx_play(3, 3, 8);          /* PRG6P 0x060BBFEC */
            /* Knockback if within 190 units (0x060BBFFA..0x060BC06E) not ported. */
            stage_collect_free(sp, sys, obj);
            return;
        }
        w0_set16(obj, 2, t);
    }
}

/* PRG6P 0x060BBBB0 (polarity 4) / 0x060BBBB6 (polarity 0): Magnet init. */
static void magnet_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    obj->b.work0[1] = (obj->handler_id == 0x060BBBB0u) ? 4u : 0u;
    obj->b.vz = (w0_s16(obj, 2) != 0) ? (int32_t)0x060BC270u : (int32_t)0x060BC258u;
    obj->b.work0[12] = (uint8_t)((uint16_t)obj->b.rot_x >> 12);
    obj->b.work0[0] = 0u;
    w0_set16(obj, 2, 0);
    obj->b.work0[13] = 1u;
    w0_set16(obj, 6, 1);
    obj->b.work0[8] = (uint8_t)((uint16_t)obj->b.rot_z >> 13);
    obj->handler = magnet_handler;
    obj->handler_id = 0x060BBC14u;
}

/* ---- NiGHTS hurt (func_0602543A) and the time it costs (func_0601B1A4) ---- */

/* func_0601B2C4: the clock's flight to the time display, its size
 * pulsing. Returns 1 once it is there. */
static int hurt_clock_fly(struct obj_node *obj)
{
    uint16_t ph = (uint16_t)(obj->b.rot_x + 0x0800);
    int32_t pulse = (int16_t)(((uint32_t)(int32_t)math_sin(ph) << 7) >> 16);
    obj->b.rot_x = (int16_t)(0x0100 + pulse);
    int16_t to = math_atan2(0x00BC0000 - obj->b.x, 0x00180000 - obj->b.y);
    int16_t dir = obj->b.rot_z;
    math_angle_step_toward(&dir, to, 0x0200);
    obj->b.rot_z = dir;
    int32_t s, c;
    math_sincos(dir, &s, &c);
    /* The x step multiplies cos by the high word of the y step's product
     * (the game reuses r4, which held the speed), so the clock flies
     * nearly straight up the screen. */
    int64_t p = (int64_t)(s << 2) * obj->b.vx;
    obj->b.x += fxmul(c << 2, (int32_t)(p >> 32));
    obj->b.y += (int32_t)(p >> 16);
    return obj->b.y <= 0x00180000;
}

/* func_0601B24C: the clock face. */
static void hurt_clock_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)user;
    if (hurt_clock_fly(obj)) {
        obj_free(sys, obj);
    }
}

/* func_0601B280: the "-5": it takes 300 ticks off the time when there. */
static void hurt_minus_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (hurt_clock_fly(obj)) {
        int32_t t = sp->gs.time_left - 300;
        sp->gs.time_left = (t > 0) ? t : 1;
        obj_free(sys, obj);
    }
}

/* func_0601B200 / func_0601B210, .L0601B220: they start low on the screen. */
static void hurt_clock_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    if (obj->handler_id == 0x0601B200u) {
        obj->handler = hurt_clock_handler;
        obj->handler_id = 0x0601B24Cu;
    } else {
        obj->handler = hurt_minus_handler;
        obj->handler_id = 0x0601B280u;
    }
    obj->b.x = 0x00B00000;
    obj->b.y = 0x00700000;
    obj->b.gfx = 0x0601440Eu;
    obj->b.rot_z = 0x4000;
    obj->b.vx = 0x00040000;
}

/* func_0601B1A4 */
static void hurt_clock_spawn(struct obj_sys *sys)
{
    static const uint32_t init_id[2] = { 0x0601B200u, 0x0601B210u };
    static const int32_t z[2] = { 0x00140000, 0x00100000 };
    struct obj_node *o[2];
    for (int k = 0; k < 2; k++) {
        int failed = 0;
        o[k] = obj_alloc(sys, OBJ_LIST_STAGE, &failed);
        if (failed) {
            return;
        }
        o[k]->handler = hurt_clock_init_handler;
        o[k]->handler_id = init_id[k];
    }
    for (int k = 0; k < 2; k++) {
        o[k]->b.z = z[k];
        o[k]->b.frame = (int16_t)(3 + k);
        o[k]->b.color = (uint16_t)(0x40 + 0x10 * k);
    }
}

/* lbl_0602552A: knocked back. */
static void player_hurt_step_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    if (player_hurt_step(&sp->pl, obj, &sp->pw)) {
        obj->handler = player_handler;
        obj->handler_id = 0x060225E0u;
    }
    draw_body(sp, obj, &sp->pl, 0);
}

/* func_0602543A */
static void player_hurt_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    live_event(sp, LIVE_HIT, &obj->b);
    if (player_hurt(&sp->pl, obj, &sp->pw)) {
        hurt_clock_spawn(sys);
    }
    obj->handler = player_hurt_step_handler;
    obj->handler_id = 0x0602552Au;
    player_hurt_step_handler(sys, obj, user);
}

int stage_enemy_hit(struct stage_play *sp)
{
    struct obj_node *pl = sp->pl_obj;
    if (sp->live.invulnerable || pl->handler != player_handler ||
        sp->pl.mode != PLAYER_MODE_FLIGHT || (sp->pl.flags & PLAYER_INPUT_LOCK))
        return 0;
    sp->live.invulnerable = 120;
    pl->handler = player_hurt_handler;
    pl->handler_id = 0x0602543A;
    return 1;
}

/* ---- Grabber (PRG1P 0x060B9390, PRG3P 0x060BBDDC, PRG6P 0x060B8B4C) ----
 * It walks along the course; when NiGHTS comes near it springs at him, and
 * if it touches him it carries him down to the ground, holding his input,
 * until he shakes free (pressing buttons) or it lands. */

#define GRAB_STATE   4   /* obj+4 */
#define GRAB_SPRINGS 5   /* obj+5: springs left before it rests */
#define GRAB_MARE    6   /* obj+6 */
#define GRAB_SHAKES  7   /* obj+7: buttons pressed while held */
#define GRAB_STEPS   10  /* obj+10: steps since it last turned */
#define GRAB_REST    11  /* obj+11: ticks before it springs again */
#define GRAB_TIMER   12  /* obj+12 (s16) */

/* math_sqrt32 (0x06007D10): square root, rounded down, always 16 steps. */
static uint32_t stage_sqrt32(uint32_t v)
{
    uint32_t root = 0, rem = 0;
    for (int i = 0; i < 16; i++) {
        rem = (rem << 2) | (v >> 30);
        v <<= 2;
        root = root * 2u + 1u;
        if (root > rem) {
            root -= 1u;
        } else {
            rem -= root;
            root += 1u;
        }
    }
    return root >> 1;
}

/* math_normalize2d (0x06007DC6): (x, y), 16.16, scaled to length 1. The
 * divider gets each value with its halves swapped below its high half. */
static void stage_normalize2d(int32_t *x, int32_t *y)
{
    uint32_t sq = (uint32_t)(((int64_t)*x * *x) >> 16) + (uint32_t)(((int64_t)*y * *y) >> 16);
    int32_t len = (int32_t)(stage_sqrt32(sq) << 8);
    uint32_t ux = (uint32_t)*x, uy = (uint32_t)*y;
    *x = math_div64((int16_t)(ux >> 16), ux << 16 | ux >> 16, len);
    *y = math_div64((int16_t)(uy >> 16), uy << 16 | uy >> 16, len);
}

static void grab_set_state(struct obj_node *obj, int8_t st)
{
    obj->b.work0[GRAB_STATE] = (uint8_t)st;
    obj->b.anim_timer = 0;
    obj->b.anim_index = 0;
    w0_set16(obj, GRAB_TIMER, 0);
}

/* func_06018B1E: obj within sqrt(r2) units of the trail NiGHTS has drawn
 * since loop_tick cuts it there: a paraloop can only start after that
 * point. Returns -1 if so. (While D_060FFE70 > 0, the two-handed ribbon,
 * it returns 0; nothing in the demos sets it.) */
static int stage_trail_cut(struct stage_play *sp, const struct obj_node *obj, int32_t r2)
{
    if (sp->trail_mgr.loop_tick < 0) {
        return 0;
    }
    int32_t n = (int32_t)sp->gs.tick_count - sp->trail_mgr.loop_tick;
    if (n <= 0) {
        return 0;
    }
    if (n > 0x98) {
        n = 0x98;
    }
    uint32_t k = sp->trail_head;
    for (int32_t back = 1;; back++) {
        k = (k - 16u) & 0x0FF0u;
        const struct trail_point *tp = &sp->trail[k >> 4];
        /* func_06017C6C */
        int32_t d = sq_hi(tp->x - obj->b.x);
        if (d < r2) {
            d += sq_hi(tp->y - obj->b.y);
            if (d < r2 && d + sq_hi(tp->z - obj->b.z) < r2) {
                sp->trail_mgr.loop_tick = (int32_t)sp->gs.tick_count - back;
                /* The ribbon there fades (D_060F6DF8): drawing. */
                return -1;
            }
        }
        if (--n == 0) {
            return 0;
        }
    }
}

/* PRG6P 0x060B9358: NiGHTS within ahead units of it along the course and
 * dy of its height. */
static int grab_sees_player(const struct stage_play *sp, const struct obj_node *obj,
                            int32_t ahead, int32_t dy)
{
    const struct obj_node *pl = sp->pl_obj;
    int32_t d = path_dist(&sp->path, obj->b.course, obj->b.course_pos,
                          pl->b.course, pl->b.course_pos);
    ahead <<= 16;
    if (d > ahead || -ahead > d) {
        return 0;
    }
    if (obj->b.y > pl->b.y) {
        return pl->b.y >= obj->b.y - dy;
    }
    return obj->b.y + dy > pl->b.y;
}

/* PRG6P 0x060B93A0: keeps it 24 units under the ceiling and 16 above the
 * ground (y grows downward). Returns 1 if it had to. */
static int grab_clamp(const struct stage_play *sp, struct obj_node *obj)
{
    int32_t top, ground;
    ground_height(&sp->ground, obj->b.x, obj->b.z, obj->b.y, &top, &ground);
    top += 24 << 16;
    ground -= 16 << 16;
    if (top > obj->b.y) {
        obj->b.y = top;
        return 1;
    }
    if (ground >= obj->b.y) {
        return 0;
    }
    obj->b.y = ground;
    return 1;
}

/* PRG6P 0x060B9168: a step along the course, the way it faces. Returns 1
 * when it should turn: it hit the ground or ceiling, or has gone 128 steps. */
static int grab_walk(const struct stage_play *sp, struct obj_node *obj)
{
    if (grab_clamp(sp, obj)) {
        obj->b.work0[GRAB_STEPS] = 0;
        return 1;
    }
    obj->b.course_pos += (obj->b.draw_flags & 0x40u) ? 0x00028000 : -0x00028000;
    if ((int8_t)obj->b.work0[GRAB_MARE] != sp->mare) {
        return 0;
    }
    int8_t n = (int8_t)obj->b.work0[GRAB_STEPS];
    if (n >= 127) {
        obj->b.work0[GRAB_STEPS] = 0;
        return 1;
    }
    obj->b.work0[GRAB_STEPS] = (uint8_t)(n + 1);
    return 0;
}

/* PRG6P 0x060B920A: carries NiGHTS down, 48 units over it, locking his
 * input. Returns 1 once he is free (*hurt 1: it reached the ground and
 * threw him; 0: he shook free). */
static int grab_carry(struct stage_play *sp, struct obj_node *obj, int *hurt)
{
    struct obj_node *pl = sp->pl_obj;
    int32_t top, ground;
    ground_height(&sp->ground, pl->b.x, pl->b.z, obj->b.y, &top, &ground);
    if (ground - (16 << 16) < obj->b.y) {
        /* 0x060B9288: on the ground, it throws NiGHTS back, hurt. */
        pl->b.vx = (int32_t)((uint32_t)-pl->b.vx << 1);
        pl->b.vy = (int32_t)((uint32_t)-pl->b.vy << 1);
        pl->handler = player_hurt_handler;
        pl->handler_id = 0x0602543Au;
        for (int k = 0; k < 3; k++) {
            /* A spark (func_06043F5A, drawing) from a random draw and
             * four more of its own. */
            for (int n = 0; n < 5; n++) {
                stage_random(sp);
            }
            sfx_play(4, 1, 55);         /* PRG6P 0x060B92D2 */
        }
        *hurt = 1;
        sp->grab_busy = 0;
        return 1;
    }
    obj->b.y += 0x00028000;
    pl->b.y = obj->b.y - 0x00300000;
    obj->b.course_pos = pl->b.course_pos;
    obj->b.course = pl->b.course;
    w0_set16(pl, 4, 0);
    pl->b.rot_z = 0;
    obj->b.rot_z = (obj->b.draw_flags & 0x40u) ? -0x4000 : 0x4000;
    sp->pl.flags |= PLAYER_INPUT_LOCK;
    sp->pl.held = 0;
    if (sp->gs.pad1.trig & 0x70u) {
        obj->b.work0[GRAB_SHAKES]++;
        if ((int8_t)obj->b.work0[GRAB_SHAKES] > 3) {
            /* 0x060B92E8: shaken off. */
            sfx_play(3, 3, 3);          /* PRG6P 0x060B92F8 */
            sp->pl.flags &= (uint8_t)~PLAYER_INPUT_LOCK;
            obj->b.work0[GRAB_REST] = 60;
            obj->b.x -= pl->b.vx;
            obj->b.y -= pl->b.vy;
            obj->b.rot_z = 0;
            *hurt = 0;
            sp->grab_busy = 0;
            return 1;
        }
    }
    return 0;
}

/* PRG6P 0x060B8BBC: the grabber. */
static void grabber_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    int8_t mare = (int8_t)obj->b.work0[GRAB_MARE];
    if (sp->mare != mare) {
        if (sp->mare > mare) {
            obj_free(sys, obj);   /* and its drawing slot (0x06035FE4) */
        }
        return;
    }
    if (obj->spawn_slot != 0u && sp->spawn.slots[obj->spawn_slot - 1u].state == -128) {
        sp->spawn.slots[obj->spawn_slot - 1u].state = 1;
        obj_free(sys, obj);
        return;
    }
    struct obj_node *pl = sp->pl_obj;
    if (sp->gs.freeze != 0) {
        goto draw;
    }
    if ((int8_t)obj->b.work0[GRAB_STATE] == -34) {
        /* Live flight moves caught enemies to the effects list after this pass. */
        return;
    }
    int hit = stage_paraloop_hit(sp, obj, 20);
    if (hit >= 0) {
        /* 0x060B8C60: caught in a paraloop (spun by func_0603C4C4). */
        obj->b.draw_flags = 0;
        obj->b.work0[0] = (uint8_t)hit;
        sp->pl.flags &= (uint8_t)~PLAYER_INPUT_LOCK;
        obj->b.work0[GRAB_STATE] = (uint8_t)-34;
        obj->b.anim_timer = 0;
        obj->b.anim_index = 0;
        obj->b.rot_x = 0x0100;
        return;
    }
    if (obj->b.draw_flags & 4u) {
        /* Dash recoil is handled with the other enemies in live.c. */
        return;
    }
    if (obj->b.draw_flags & 2u) {
        obj->b.work0[GRAB_STATE] = (uint8_t)-2;   /* held by NiGHTS */
        goto offer;
    }
    if ((int8_t)obj->b.work0[GRAB_STATE] < 0) {
        grab_set_state(obj, 0);
    }
    int8_t st = (int8_t)obj->b.work0[GRAB_STATE];
    const struct enemy_type *type = enemy_type_for(sp->gs.stage, obj->handler_id);
    spr_anim_step(sp, obj, enemy_script(sp, type, st));
    switch (st) {
    case 0:     /* 0x060B8E6C: walking */
        if (grab_walk(sp, obj)) {
            grab_set_state(obj, 1);
        }
        if (w0_s16(obj, GRAB_TIMER) != 0) {
            w0_set16(obj, GRAB_TIMER, (int16_t)(w0_s16(obj, GRAB_TIMER) - 1));
            break;
        }
        if (stage_trail_cut(sp, obj, 36) == -1) {
            grab_set_state(obj, 7);
            break;
        }
        if (grab_sees_player(sp, obj, 105, 0x00600000) && obj->b.work0[GRAB_REST] == 0u) {
            grab_set_state(obj, 3);
            w0_set16(obj, GRAB_TIMER, 8);
            obj->b.work0[GRAB_SPRINGS] = 3;
        }
        break;
    case 1:     /* 0x060B8ED8: turning round */
        if (obj->b.anim_index == 5u) {
            obj->b.draw_flags ^= 0x40u;
            grab_set_state(obj, 0);
        }
        break;
    case 3: {   /* 0x060B8EEE: crouching to spring at NiGHTS */
        int16_t t = (int16_t)(w0_s16(obj, GRAB_TIMER) - 1);
        w0_set16(obj, GRAB_TIMER, t);
        if (t > 0) {
            break;
        }
        int32_t dx = path_dist(&sp->path, obj->b.course, obj->b.course_pos,
                               pl->b.course, pl->b.course_pos);
        int32_t dy = pl->b.y - obj->b.y;
        obj->b.rot_z = math_atan2(dx, dy);
        stage_normalize2d(&dx, &dy);
        obj->b.vx = (int32_t)((uint32_t)dx << 3);
        obj->b.vy = (int32_t)((uint32_t)dy << 3);
        grab_set_state(obj, 2);
        obj->b.work0[GRAB_SHAKES] = 0;
        w0_set16(obj, GRAB_TIMER, 36);
        goto draw;
    }
    case 2:     /* 0x060B8F5C: springing */
        if (((uint32_t)pl->b.work64 >> 24) != 0u || sp->pl.mode == PLAYER_MODE_HOLD ||
            sp->pl.mode == 20u || sp->grab_busy != 0u || pl->b.work0[6] != 0u) {
            goto rest;
        }
        if (grab_sees_player(sp, obj, 21, 0x00180000)) {
            if (sp->pl.dash_timer != 0u) {
                obj->b.draw_flags |= 4;  /* 0x060B9068: dash knockback */
                return;
            }
            sfx_play(3, 3, 2);          /* PRG6P 0x060B903C */
            grab_set_state(obj, 4);
            obj->b.work0[GRAB_SHAKES] = 0;
            goto draw;
        }
        if (stage_trail_cut(sp, obj, 36) == -1) {
            grab_set_state(obj, 7);
        } else {
            int16_t t = (int16_t)(w0_s16(obj, GRAB_TIMER) - 1);
            w0_set16(obj, GRAB_TIMER, t);
            if (t <= 0) {
                obj->b.work0[GRAB_SPRINGS]--;
                if (obj->b.work0[GRAB_SPRINGS] == 0u) {
                    goto rest;
                }
                grab_set_state(obj, 3);
                w0_set16(obj, GRAB_TIMER, 10);
            }
        }
        goto spring;
    rest:
        grab_set_state(obj, 0);
        w0_set16(obj, GRAB_TIMER, 100);
        obj->b.rot_z = 0;
    spring:
        obj->b.course_pos += obj->b.vx;
        obj->b.y += obj->b.vy;
        if (grab_clamp(sp, obj)) {
            obj->b.vy = -obj->b.vy;
        }
        goto draw;
    case 4: {   /* 0x060B9094: holding NiGHTS */
        int hurt;
        pl->b.work64 = (int32_t)(((uint32_t)pl->b.work64 & 0x00FFFFFFu) | (60u << 24));
        sp->grab_busy = 1;
        if (pl->b.work0[6] != 0u) {
            /* The child: goes on to 0x060B90C4 with r14 as it was. Not
             * ported; the child can't reach it. */
            goto draw;
        }
        if (grab_carry(sp, obj, &hurt)) {
            grab_set_state(obj, hurt ? 6 : 5);
        }
        goto draw;
    }
    case 5:     /* 0x060B90EA: resting after NiGHTS shook free */
        if ((int8_t)obj->b.work0[GRAB_REST] > 0) {
            obj->b.work0[GRAB_REST]--;
            if (obj->b.work0[GRAB_REST] != 0u) {
                goto draw;
            }
        }
        obj->b.work0[GRAB_REST] = 0;
        grab_set_state(obj, 0);
        w0_set16(obj, GRAB_TIMER, 100);
        goto draw;
    case 6:     /* 0x060B910E: gone, after throwing NiGHTS */
        sp->pl.flags &= (uint8_t)~PLAYER_INPUT_LOCK;
        if (obj->spawn_slot != 0u) {
            sp->spawn.slots[obj->spawn_slot - 1u].state = -2;
        }
        obj_free(sys, obj);
        return;
    case 7:     /* 0x060B9138: cut the trail: shrinks back */
        if (obj->b.anim_index > 5u) {
            /* Trail-cut offsets follow the sprite set in each overlay. */
            const uint8_t *d = stage_mem(sp, obj->b.gfx + 0xADCu + 32u, 8u);
            if (d) {
                obj->b.x -= (int32_t)be32(d);
                obj->b.y -= (int32_t)be32(d + 4);
            }
            obj->b.rot_z = 0;
            grab_set_state(obj, 0);
        }
        break;
    }
offer:
    touch_add(&sp->touch, obj, 40, 0x100u);
draw:
    if (sp->gs.draw_pass != 0u) {
        path_place_obj(&sp->path, obj);
    }
}

/* PRG6P 0x060B8B4C: the grabber's init. */
static void grabber_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    sp->grab_busy = 0;
    const struct enemy_type *type = enemy_type_for(sp->gs.stage, obj->handler_id);
    obj->b.gfx = PRG_OVERLAY_BASE + type->gfx;
    obj->b.rot_x = 0x0100;
    obj->b.work0[GRAB_STATE] = 0;
    obj->b.anim_timer = 0;
    obj->b.anim_index = 0;
    w0_set16(obj, GRAB_TIMER, 0);
    obj->b.work0[GRAB_MARE] = (uint8_t)((uint32_t)(int32_t)obj->b.rot_z >> 12);
    obj->b.rot_z = 0;
    /* 0x0603CE70: a drawing slot for its shading. */
    obj->handler = grabber_handler;
    obj->handler_id += 0x70;
}

/* PRG3P 0x060BB71C, PRG4P 0x060BC5A4, PRG5P 0x060BB540. The
 * same enemy floats along a course, turns to face the player, closes in
 * and strikes. States 2..4 interact with Nightopians, still unported. */
enum strike_state { FLOATING = 0, SWING = 1, TURNING = 5, APPROACH = 6, HELD = 7 };

static void enemy_state(struct obj_node *o, unsigned state, int ticks)
{
    o->b.work0[4] = 4*state;
    o->b.anim_index = o->b.anim_timer = 0;
    w0_set16(o, 6, ticks);
}

static void striker_step(struct stage_play *sp, struct obj_node *o, int32_t d, int t)
{
    struct obj_body *b = &o->b;
    struct obj_body *pl = &sp->pl_obj->b;
    int face = (int8_t)b->work0[5];
    int32_t dy = pl->y - b->y;
    switch (b->work0[4] / 4) {
    case FLOATING: {
        if (t <= 0) {
            if ((d ^ face) <= 0) enemy_state(o, TURNING, 35);
            else if (stage_obj_near_player(sp, b->x, b->y, b->z, 200 << 16) >= 0)
                enemy_state(o, APPROACH, 30);
        }
        b->y += b->vy;
        int16_t phase = w0_s16(o, 8) + 127;
        w0_set16(o, 8, phase);
        int32_t sn, cs;
        math_sincos(phase, &sn, &cs);
        b->course_pos += sn * 4;
        b->rot_z -= b->rot_z >> 4;
        break;
    }
    case TURNING:
        if (t <= 0) {
            b->draw_flags ^= 0x40;
            b->work0[5] = (uint8_t)-face;
            enemy_state(o, FLOATING, 180);
        }
        break;
    case APPROACH:
        if (t <= 0) {
            enemy_state(o, SWING, 39);
            sfx_play(3, 3, 1);
        }
        b->course_pos += d > 0 ? 0xE000 : -0xE000;
        b->y += dy > 0 ? 0xA000 : -0xA000;
        break;
    case SWING:
        if (t <= 0) enemy_state(o, FLOATING, 45);
        /* PRG3P 0x060BBBF0. The leading half of the arc hits above
         * the enemy and the trailing half below it. */
        if (t > 0 && t <= 19 && ((dy > 0) == (t <= 14)) && (d ^ face) > 0 &&
            !((uint32_t)pl->work64 >> 24) && !sp->pl.hit_cooldown && !sp->pl.dash_timer &&
            stage_obj_near_player(sp, b->x, b->y, b->z, 88 << 16) >= 0) {
            if (stage_enemy_hit(sp)) {
                pl->vx = face * 0x40000;
                pl->vy = (int32_t)(0u - (uint32_t)pl->vy * 4u);
            }
        }
        break;
    case HELD:
        if (t < 0) {
            b->work0[5] = (uint8_t)-1;
            b->vy = 0x8000;
            enemy_state(o, FLOATING, 180);
        }
        break;
    }
}

/* PRG2P 0x060BC7AE, PRG5P 0x060BBC56, PRG6P 0x060B942E.
 * On an approaching pass it matches speed, spins as it brakes, then
 * attacks. States 4, 5 and 7 depend on the Nightopian simulation. */
enum chase_state { DRIFT, PURSUIT, CHARGE, ATTACK, CHASE_HELD = 6 };

static void chase_state(struct obj_node *o, enum chase_state state, int ticks)
{
    enemy_state(o, state, ticks);
    o->b.work0[5] = 0;
    if (state == DRIFT) {
        o->b.vx = 0;
        o->b.rot_z = 0;
        w0_set16(o, 8, 12);
    }
}

static void chase_step(struct stage_play *sp, struct obj_node *o, const struct enemy_type *e,
                       int32_t d, int t)
{
    struct obj_body *b = &o->b;
    struct obj_body *pl = &sp->pl_obj->b;
    const int8_t *wave = (const int8_t *)stage_mem(sp, PRG_OVERLAY_BASE + e->init - 14, 14);
    if (!wave) return;
    unsigned dist = d < 0 ? 0u - (unsigned)d : (unsigned)d;
    int state = b->work0[4] / 4;
    switch (state) {
    case DRIFT:
    case PURSUIT: {
        if (state == DRIFT) {
            if (t < 0) {
                w0_set16(o, 6, 0);
                if (dist <= (200 << 16) && !pl->work0[6] && (d ^ pl->vx) < 0 &&
                    (pl->vx > 0x20000 || pl->vx < -0x20000)) {
                    b->vz = d;
                    b->vx = pl->vx - (pl->vx >> 2) + (pl->vx < 0 ? -0x20000 : 0x20000);
                    b->vy = 0;
                    chase_state(o, PURSUIT, 180);
                    break;
                }
            }
            b->vx += w0_s16(o, 8) * 256;
            if (b->vx > 0x20000 || b->vx < -0x20000) w0_set16(o, 8, -w0_s16(o, 8));
        } else {
            if (dist > (1024 << 16)) {
                chase_state(o, DRIFT, 120);
                break;
            }
            if (t < 0 || (d ^ b->vz) < 0 || (t <= 90 && b->vx >= -0x20000 && b->vx <= 0x20000)) {
                t = 30;
                chase_state(o, CHARGE, t);
            }
            b->vz = d;
            if (!(t & 47)) b->vx = (b->vx >> 1) + ((pl->vx - (pl->vx >> 2)) >> 1);
            if (!(t & 15)) {
                /* The original varies pursuit height using the Saturn pool address. */
                unsigned addr = 0x060D0010u + 96u * obj_index(&sp->gs.objs, o);
                int16_t seed = (int16_t)((addr & 0xff00) | ((addr >> 16) & 255));
                int offset = (100 << 16) + seed * 128;
                b->vy = (pl->y + (b->y > pl->y ? offset : -offset) - b->y) >> 5;
            }
        }
        if (++b->work0[5] == 28) b->work0[5] = 0;
        unsigned phase = b->work0[5] / 4;
        b->course_pos += b->vx + (int16_t)(b->vx >> 10) * wave[phase];
        b->y += state == DRIFT ? wave[7+phase] * 2048 : b->vy + wave[7+phase] * 4096;
        break;
    }
    case CHARGE: {
        if (dist > (500 << 16)) {
            chase_state(o, DRIFT, 0);
            break;
        }
        if (t < 0) {
            chase_state(o, ATTACK, 120);
            sfx_play(3, 3, 4);
        }
        int32_t old = b->vx;
        b->vx -= b->vx >> 5;
        if ((old ^ b->vx) & 3) b->rot_z += b->vx > 0 ? 128 : -128;
        b->course_pos += b->vx;
        break;
    }
    case ATTACK:
        b->rot_z = 0;
        if (dist > (500 << 16) || t < 0) {
            chase_state(o, DRIFT, 120);
            break;
        }
        if (!((uint32_t)pl->work64 >> 24) && !pl->work0[6] && !sp->pl.hit_cooldown &&
            !sp->pl.dash_timer && stage_obj_near_player(sp, b->x, b->y, b->z, 50 << 16) >= 0 &&
            stage_enemy_hit(sp)) {
            pl->vx = pl->vx > 0 ? -0x50000 : 0x50000;
            pl->vy = pl->vy > 0 ? -0x50000 : 0x50000;
            t = 24;
            w0_set16(o, 6, t);
        }
        if (!(t & 15)) sfx_play(3, 3, 4);
        break;
    case CHASE_HELD:
        if (t < 0) chase_state(o, DRIFT, 120);
        break;
    }
}

static void scripted_enemy_handler(struct obj_sys *sys, struct obj_node *o, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &o->b;
    const struct obj_body *pl = &sp->pl_obj->b;
    if (spawn_check_despawn(&sp->spawn, sys, o) || b->work0[10] != sp->mare) return;
    const struct enemy_type *e = enemy_type_for(sp->gs.stage, o->handler_id);
    int chase = e->motion == CHASE;
    if (!chase && !near_2d(b->x - pl->x, b->z - pl->z, 0x10000)) return;
    if (!sp->gs.freeze) {
        if (b->draw_flags & 4) return;  /* knocked away */
        if (b->draw_flags & 2) {
            if (chase && b->work0[4] != 4*CHASE_HELD) chase_state(o, CHASE_HELD, 180);
            if (!chase && b->work0[4] != 4*HELD) enemy_state(o, HELD, 180);
        }
        touch_add(&sp->touch, o, chase ? 40 : 48, 0x100);
        int t = w0_s16(o, 6) - 1;
        w0_set16(o, 6, t);
        int32_t d = path_dist(&sp->path, b->course, b->course_pos, pl->course, pl->course_pos);
        if (chase) chase_step(sp, o, e, d, t);
        else striker_step(sp, o, d, t);
    }
    if (chase && b->work0[4] == 4*CHARGE) b->frame = 0;
    else spr_anim_step(sp, o, enemy_script(sp, e, b->work0[4] / 4));
    if (sp->gs.draw_pass) {
        if (chase) b->draw_flags = (b->draw_flags & ~0x40) | (b->vx >= 0 ? 0x40 : 0);
        path_place_obj(&sp->path, o);
        int32_t top, floor;
        ground_height(&sp->ground, b->x, b->z, b->y, &top, &floor);
        int clearance = (chase ? 60 : 80) << 16;
        top += clearance;
        floor -= clearance;
        if (b->y > floor || b->y < top) {
            b->y = b->y > floor ? floor : top;
            if (!chase) b->vy = -b->vy;
        }
    }
}

static void scripted_enemy_init(struct obj_sys *sys, struct obj_node *o, void *user)
{
    (void)sys;
    const struct stage_play *sp = user;
    const struct enemy_type *e = enemy_type_for(sp->gs.stage, o->handler_id);
    o->b.work0[10] = ((uint16_t)o->b.rot_z >> 12) & 3;
    o->b.rot_z = 0;
    o->b.rot_x = 0x100;
    o->b.frame = -1;
    o->b.gfx = PRG_OVERLAY_BASE + e->gfx;
    if (e->motion == CHASE) chase_state(o, DRIFT, 0);
    else {
        o->b.work0[5] = (uint8_t)-1;
        o->b.vy = 0x8000;
        enemy_state(o, FLOATING, 180);
    }
    o->handler = scripted_enemy_handler;
}

/* func_0601762C: point-in-shape test (returns 0 if inside, -1 if outside). */
static int shape_contains_point(const uint8_t *shape, int32_t scale,
                                int32_t ox, int32_t oy, int32_t oz,
                                int16_t rot_y, int16_t rot_z,
                                int32_t px, int32_t py, int32_t pz)
{
    int32_t x = px - ox, y = py - oy, z = pz - oz;
    int32_t s, c;
    if (rot_y != 0) {
        math_sincos(rot_y, &s, &c);
        s <<= 2;
        c <<= 2;
        int32_t nx = fxmul(c, x) - fxmul(s, z);
        int32_t nz = fxmul(c, z) + fxmul(s, x);
        x = nx;
        z = nz;
    }
    if (rot_z != 0) {
        math_sincos(rot_z, &s, &c);
        s <<= 2;
        c <<= 2;
        int32_t nx = fxmul(c, x) + fxmul(s, y);
        int32_t ny = fxmul(c, y) - fxmul(s, x);
        x = nx;
        y = ny;
    }
    int16_t type = (int16_t)be16(shape);
    int32_t y0 = (int32_t)(int16_t)be16(shape + 2) * scale - (32 << 16);
    int32_t y1 = (int32_t)(int16_t)be16(shape + 4) * scale + (32 << 16);
    if (y < y0 || y > y1) {
        return -1;
    }
    if (type == 0) {
        x -= (int32_t)(int16_t)be16(shape + 6) * scale;
        z -= (int32_t)(int16_t)be16(shape + 8) * scale;
        int32_t rad = (int32_t)(int16_t)be16(shape + 10) * scale + (8 << 16);
        int32_t rad2 = math_mul_hi(rad, rad);
        int32_t d2 = math_mul_hi(x, x);
        if (d2 >= rad2) {
            return -1;
        }
        d2 += math_mul_hi(z, z);
        return (d2 >= rad2) ? -1 : 0;
    }
    int32_t x0 = (int32_t)(int16_t)be16(shape + 6) * scale - (8 << 16);
    int32_t z0 = (int32_t)(int16_t)be16(shape + 8) * scale - (8 << 16);
    int32_t x1 = (int32_t)(int16_t)be16(shape + 10) * scale + (8 << 16);
    int32_t z1 = (int32_t)(int16_t)be16(shape + 12) * scale + (8 << 16);
    return (x < x0 || z < z0 || x > x1 || z > z1) ? -1 : 0;
}

/* 0x0603EDB4 / func_0603EDCC: wind current (pushes NiGHTS along rot_z). */
static void wind_current_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj)) {
        return;
    }
    const struct obj_node *pl = sp->pl_obj;
    if (pl->b.work0[6] != 0u || sp->gs.freeze != 0) {
        return;
    }
    const uint8_t *shape = stage_mem(sp, 0x0603D9AAu, 14u);
    int32_t strength = rd_w0_i32(obj, 0);
    if (shape && shape_contains_point(shape, 0x00010000,
                                      obj->b.x, obj->b.y, obj->b.z,
                                      obj->b.rot_y, obj->b.rot_z,
                                      pl->b.x, pl->b.y, pl->b.z) == 0) {
        strength += 0x00008000;
        if (strength > 0x00060000) {
            strength = 0x00060000;
        }
    } else {
        strength -= 0x00002000;
        if (strength < 0) {
            strength = 0;
        }
    }
    wr_w0_i32(obj, 0, strength);
    int32_t s, c;
    math_sincos(obj->b.rot_z, &s, &c);
    int32_t r4 = fxmul(s << 2, strength);
    int32_t r5 = fxmul(c << 2, strength);
    sp->push_vx -= r4;
    sp->push_vy += r5;
}

/* 0x0603EDA0: wind current init. */
static void wind_current_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)user;
    wr_w0_i32(obj, 0, 0);
    obj->handler = wind_current_handler;
    obj->handler_id = 0x0603EDB4u;
}

/* ---- Alps (stage 0): Spring Valley waterfall (PRG1P 0x060BAC72) ---- */

/* PRG1P 0x060BAB20: waterfall downward stream on obj_list_effect. */
static void alps_waterfall_stream_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (obj->b.work64 > 0 && (uint32_t)obj->b.work64 <= sp->spawn.count &&
        sp->spawn.slots[obj->b.work64 - 1].state != 0) {
        obj_free(sys, obj);
        return;
    }
    struct obj_node *pl = sp->pl_obj;
    int32_t px = pl->b.x, py = pl->b.y, pz = pl->b.z, pcp = pl->b.course_pos;
    int r = solid_collide(sp, obj, (uint32_t)rd_w0_i32(obj, 8), 0x00010000,
                          obj->b.x, obj->b.y, obj->b.z, 0,
                          obj->b.rot_y, obj->b.rot_z, NULL);
    pl->b.x = px;
    pl->b.y = py;
    pl->b.z = pz;
    pl->b.course_pos = pcp;

    int32_t push = 0;
    if (r == 0) {
        if (rd_w0_i32(obj, 4) == 0) {
            sfx_play(3, 3, 10);         /* PRG1P 0x060BAB80 */
            wr_w0_i32(obj, 4, 4);
        }
        if (pl->b.work0[6] == 0u) {
            push = rd_w0_i32(obj, 0) + 0x00010000;
            if (push > 0x00080000) {
                push = 0x00080000;
            }
            wr_w0_i32(obj, 0, push);
        }
    } else {
        wr_w0_i32(obj, 4, 0);
        if (pl->b.work0[6] == 0u) {
            push = rd_w0_i32(obj, 0);
            if (push > 0) {
                push -= 0x00010000;
                if (push <= 0) {
                    push = 0;
                }
                wr_w0_i32(obj, 0, push);
            }
        }
    }
    sp->push_vy += push;
}

/* PRG1P 0x060BAC72 -> 0x060BAAD2: Spring Valley waterfall init. */
static void alps_waterfall_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)user;
    wr_w0_i32(obj, 8, (int32_t)0x060BACA0u);
    obj->b.work0[1] = 0u;
    obj->handler = solid_unit_handler;
    obj->handler_id = 0x060BA9F0u;
    int failed = 0;
    struct obj_node *ch = obj_alloc(sys, OBJ_LIST_EFFECT, &failed);
    if (!failed) {
        ch->handler = alps_waterfall_stream_handler;
        ch->handler_id = 0x060BAB20u;
        wr_w0_i32(ch, 8, (int32_t)0x060BACCCu);
        wr_w0_i32(ch, 4, 0);
        wr_w0_i32(ch, 0, 0);
        ch->b.x = obj->b.x;
        ch->b.y = obj->b.y;
        ch->b.z = obj->b.z;
        ch->b.rot_y = obj->b.rot_y;
        ch->b.rot_x = obj->b.rot_x;
        ch->b.course_pos = obj->b.course_pos;
        ch->b.course = obj->b.course;
        ch->b.work64 = (int32_t)obj->spawn_slot;
    }
}

/* 0x0604053C: a booster: flying within 40 units of it sends NiGHTS dashing
 * along its rot_z (func_0602441C). */
static void booster_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (spawn_check_despawn(&sp->spawn, sys, obj) || sp->gs.freeze != 0 ||
        ((uint32_t)sp->pl_obj->b.work64 >> 24) != 0u) {
        return;
    }
    if (stage_obj_near_player(sp, obj->b.x, obj->b.y, obj->b.z, 40 << 16) >= 0) {
        live_event(sp, LIVE_BOOST, &obj->b);
        player_dash_launch(&sp->pl, sp->pl_obj, obj, 0x00040000);
        sfx_play(3, 1, 27);     /* 0x06040598 */
        /* Also restarts the current's animation (D_06040538, func_060404CE). */
    }
}

/* ---- Forest (stage 4): the swaying poles (PRG3P 0x060B0DF0) ----
 * The pole, on obj_list_stage, has a grip on obj_list_manager that NiGHTS
 * takes hold of (a TOUCH_RIDE hold), always at its own height. Held, the grip
 * sways along the course, out from the pole and back, and NiGHTS rides it;
 * the swing coming back round shakes NiGHTS off. The game keeps pointers to
 * each other at obj+12 of both; here they are pool indices. The grip's obj+16
 * (32 bits) is how far it has swayed, obj+32 how fast. */

static struct obj_node *pole_link(struct obj_sys *sys, const struct obj_node *obj)
{
    int16_t idx = w0_s16(obj, 12);
    return (idx >= 0 && idx < OBJ_POOL_COUNT) ? &sys->pool[idx] : NULL;
}

static int32_t pole_sway(const struct obj_node *grip)
{
    return (int32_t)(((uint32_t)(uint16_t)grip->b.work16 << 16) | grip->b.color);
}

static void pole_set_sway(struct obj_node *grip, int32_t v)
{
    grip->b.work16 = (int16_t)((uint32_t)v >> 16);
    grip->b.color = (uint16_t)v;
}

/* PRG3P 0x060B12D8: the swing shakes NiGHTS off: input locked until motion
 * 51, and the held button counts as let go (func_06022988). */
static void pole_shake_off(struct stage_play *sp, const struct obj_node *grip)
{
    if ((grip->b.draw_flags & 0x10u) || !(grip->b.draw_flags & 2u)) {
        return;
    }
    sp->pl.flags |= PLAYER_INPUT_LOCK;
    sp->pl.motion_wait = 51;
    sp->pl.dash = 112;
    sp->pl.held = 0;
}

/* PRG3P 0x060B10B8: the grip. */
static void pole_grip_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_node *pl = sp->pl_obj;
    touch_add(&sp->touch, obj, 64, TOUCH_RIDE | TOUCH_GRAB | TOUCH_DASH_GRAB);
    uint8_t was = obj->b.work0[8];
    uint8_t f = obj->b.draw_flags;
    obj->b.work0[8] = f;
    if (!(f & 0x10u) && (f & 4u)) {
        /* Dashed through (func_060268F8): NiGHTS keeps the swing's speed. */
        obj->b.draw_flags = (uint8_t)(f & ~4u);
        pl->b.vx += obj->b.vx;
    } else if (!(f & 0x10u) && (f & 2u)) {
        /* Held: NiGHTS holds on here (r13+24..30), and the first tick the
         * grip takes NiGHTS' speed. */
        sp->pl.hold_pos[1] = (int16_t)((uint32_t)obj->b.x >> 16);
        sp->pl.hold_pos[3] = (int16_t)((uint32_t)obj->b.z >> 16);
        sp->pl.hold_pos[0] = (int16_t)((uint32_t)obj->b.course_pos >> 16);
        sp->pl.hold_course = obj->b.course;
        if (!(was & 2u)) {
            obj->b.vx = pl->b.vx;
        }
    } else {
        obj->b.draw_flags = (uint8_t)(f & ~4u);
        obj->b.y = pl->b.y;
    }

    /* PRG3P 0x060B122C: the sway slows by 0x3000 a tick going out and speeds
     * up by as much coming back, twice that against its swing; it stops dead
     * on passing the pole. */
    int32_t v = obj->b.vx;
    int32_t d = pole_sway(obj);
    if (d != v || v != 0) {
        if (d >= 0) {
            if (v > 0) {
                v -= 0x6000;
                if (v <= 0) {
                    pole_shake_off(sp, obj);
                }
                d += v;
                if (d < 0) {
                    v = 0;
                    d = 0;
                }
            } else {
                v -= 0x3000;
                d += v;
            }
        } else if (v >= 0) {
            v += 0x3000;
            d += v;
        } else {
            v += 0x6000;
            if (v >= 0) {
                pole_shake_off(sp, obj);
            }
            d += v;
            if (d >= 0) {
                v = 0;
                d = 0;
            }
        }
    }
    obj->b.vx = v;
    if (d >= 0x00C40000) {
        d = 0x00C40000;
    } else if (d < -0x00C40000) {
        d = -0x00C40000;
    }
    pole_set_sway(obj, d);
    struct obj_node *pole = pole_link(sys, obj);
    if (pole) {
        obj->b.course_pos = pole->b.course_pos + d;
        obj->b.course = pole->b.course;
    }
    if (d == 0x00C40000) {
        pole_shake_off(sp, obj);
    }
    path_place_obj(&sp->path, obj);
}

/* PRG3P 0x060B0F10: the pole goes with its grip. */
static void pole_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (obj->spawn_slot == 0u || obj->spawn_slot > sp->spawn.count) {
        return;
    }
    struct spawn_slot *sl = &sp->spawn.slots[obj->spawn_slot - 1u];
    if (sl->state < 0) {
        sl->state = 1;
        struct obj_node *grip = pole_link(sys, obj);
        if (grip) {
            obj_free(sys, grip);
        }
        obj_free(sys, obj);
    }
}

/* PRG3P 0x060B0DF0: the pole's init. (obj+9 = rot_x >> 12 picks its bent
 * model's buffer, 0x060F30F8 + 968 * n, for the draw.) */
static void pole_init_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    int failed = 0;
    struct obj_node *grip = obj_alloc(sys, OBJ_LIST_MANAGER, &failed);
    if (failed) return;
    grip->handler = pole_grip_handler;
    grip->handler_id = 0x060B10B8u;
    w0_set16(grip, 12, (int16_t)obj_index(sys, obj));
    w0_set16(obj, 12, (int16_t)obj_index(sys, grip));
    grip->b.course_pos = obj->b.course_pos;
    grip->b.course = obj->b.course;
    obj->b.work0[9] = (uint16_t)obj->b.rot_x >> 12;
    obj->handler = pole_handler;
    obj->handler_id = 0x060B0F10u;
    path_place_obj(&sp->path, obj);
}

/* Local PRG billboards. Their graphics tables use the same frame layout
 * as the generic placement sprites, but the handler supplies the address. */
static int bind_billboard(struct stage_play *sp, struct obj_node *o)
{
    struct obj_body *b = &o->b;
    uint32_t script = 0;
    unsigned scale = 256;
    switch (o->handler_id) {
    case 0x060BAD54:
        if (sp->gs.stage != 0) return 0;
        b->gfx = 0x060B840C;
        script = 0x060B8456;
        break;
    case 0x060BB044:
        if (sp->gs.stage != 0) return 0;
        b->gfx = 0x060B88C0;
        script = 0x060B8920;
        break;
    case 0x060B0738:
        if (sp->gs.stage != 2) return 0;
        b->gfx = 0x060BBD70;
        scale = be16(b->work0+4);
        break;
    case 0x060B12C0:
        if (sp->gs.stage != 2) return 0;
        b->gfx = 0x060BBD88;
        path_place_obj(&sp->path, o);
        break;
    case 0x060BE39C: {
        if (sp->gs.stage != 8) return 0;
        b->gfx = 0x060BB4BC;
        int32_t ceiling, floor;
        ground_height(&sp->ground, b->x, b->z, b->y, &ceiling, &floor);
        b->y = b->rot_x ? ceiling : floor;
        break;
    }
    default: return 0;
    }
    wr_w0_i32(o, 0, script);
    w0_set16(o, 4, scale);
    o->handler_id = script ? 0x0603D108 : 0x0603D170;
    o->handler = scenery_handler;
    return 1;
}

/* Default handler for unported decorative/stage objects: despawn when out of window. */
static void stage_obj_stub_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    spawn_check_despawn(&sp->spawn, sys, obj);
}

static void garden_pulse_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    if (!spawn_check_despawn(&sp->spawn, sys, obj) && !sp->gs.draw_pass)
        obj->b.work64 = (uint16_t)(obj->b.work64 + 0x400);
}

/* Binds C handlers to objects allocated by spawn_sys from PRG*P.BIN. */
static void stage_spawn_bind(struct obj_node *obj, uint16_t record_idx, void *user)
{
    (void)record_idx;
    struct stage_play *sp = user;
    if (sp->live.status && sp->gs.stage == 6 && obj->handler_id == 0x060BD574) {
        obj->b.work64 = (uint16_t)stage_random(sp);
        obj->handler = garden_pulse_handler;
        return;
    }
    if (sp->live.status && sp->gs.stage == 4 &&
        (obj->handler_id == 0x060BD234 || obj->handler_id == 0x060BD698)) {
        obj->handler = obj->handler_id == 0x060BD234 ? forest_breakable_handler : forest_grip_handler;
        return;
    }
    if (sp->live.status && obj->handler_id == 0x0604332C) {
        obj->handler = breakable_handler;
        return;
    }
    if (sp->live.status && (obj->handler_id == 0x06042E48 ||
        obj->handler_id == 0x06042E5C || obj->handler_id == 0x06042E70)) {
        obj->handler = hidden_bonus_handler;
        return;
    }
    if (sp->live.status && (bind_billboard(sp, obj) || bind_solid_prop(sp, obj))) return;
    if (obj->handler_id == 0x0603D8A0u) {
        obj->handler = palace_init_handler;
        return;
    }
    if (obj->handler_id == 0x0603D000u) {
        obj->handler = static_solid_init_handler;
        return;
    }
    if (obj->handler_id == 0x0603D108u || obj->handler_id == 0x0603D170u) {
        obj->handler = scenery_handler;
        return;
    }
    if (sp->live.status && sp->gs.stage == 10 && obj->handler_id == 0x060BD3E0u)
        obj->handler_id = 0x06042850u;
    if (obj->handler_id == 0x06042850u || obj->handler_id == 0x06042B50u) {
        obj->handler = item_init_handler;
        return;
    }
    if (sp->gs.stage == 0 && obj->handler_id == 0x060BAC72u) {
        obj->handler = alps_waterfall_init_handler;
        return;
    }
    if (sp->gs.stage == 6 && obj->handler_id == 0x060B0528u) {
        obj->handler = geyser_init_handler;
        return;
    }
    if (obj->handler_id == 0x0604053Cu || (sp->live.status && obj->handler_id == 0x06040648u)) {
        obj->handler = booster_handler;
        return;
    }
    if (sp->gs.stage == 4 && obj->handler_id == 0x060B0DF0u) {
        obj->handler = pole_init_handler;
        return;
    }
    if (obj->handler_id == 0x0603EDA0u) {
        obj->handler = wind_current_init_handler;
        return;
    }
    if (sp->gs.stage == 6 && obj->handler_id == 0x060B0C58u) {
        obj->handler = launcher_init_handler;
        return;
    }
    if (sp->gs.stage == 2 && obj->handler_id == 0x060BD020u) {
        obj->handler = hopper_init_handler;
        return;
    }
    if (sp->gs.stage == 8 && obj->handler_id == 0x060BD1E4u) {
        obj->handler = rubber_spring_init_handler;
        return;
    }
    if (sp->live.status && sp->gs.stage == 8 && obj->handler_id == GATE_IDLE) {
        obj->handler = museum_gate_handler;
        return;
    }
    if (sp->gs.stage == 8 && obj->handler_id == 0x060BDFA0u) {
        obj->handler = rubber_cannon_init_handler;
        return;
    }
    if (sp->gs.stage == 8 &&
        (obj->handler_id == 0x060BE86Cu || obj->handler_id == 0x060BE888u ||
         obj->handler_id == 0x060BE8A4u || obj->handler_id == 0x060BE8C0u ||
         obj->handler_id == 0x060BE8F6u)) {
        obj->handler = rubber_solid_init_handler;
        return;
    }
    if (sp->gs.stage == 10 &&
        (obj->handler_id == 0x060BBBB0u || obj->handler_id == 0x060BBBB6u)) {
        obj->handler = magnet_init_handler;
        return;
    }
    const struct enemy_type *e = enemy_type_for(sp->gs.stage, obj->handler_id);
    if (e && e->motion == GRAB) {
        obj->handler = grabber_init_handler;
        return;
    }
    if (e && (e->motion == STRIKE || e->motion == CHASE) && sp->live.status) {
        obj->handler = scripted_enemy_init;
        return;
    }
    obj->handler = stage_obj_stub_handler;
}

/* func_06011538 / func_0601158C: per-frame sliding-window stage spawner. */
static void spawner_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)obj;
    struct stage_play *sp = user;
    int16_t px = (int16_t)((uint32_t)sp->pl_obj->b.x >> 16);
    int16_t pz = (int16_t)((uint32_t)sp->pl_obj->b.z >> 16);
    spawn_step(&sp->spawn, sys, px, pz);
}

/* func_06017F80, .L06018132: follows which way NiGHTS rolls, every other
 * tick. Reversing the roll restarts the trail a paraloop can form from. */
static void trail_follow_turn(struct stage_play *sp)
{
    const struct obj_node *pl = sp->pl_obj;
    int32_t tick = (int32_t)sp->gs.tick_count;
    /* Launched (morph 11) or slow, NiGHTS can't paraloop. (So too while
     * D_060446C8 is set; nothing in the demos sets it.) */
    if ((sp->pl.anim.morph_id & 127) == 11 || rd_w0_i32(pl, 0) < 0x00010000) {
        sp->trail_mgr.turn_tick = -1;
        sp->trail_mgr.loop_tick = -1;
        return;
    }
    if (sp->trail_mgr.turn_tick < 0) {
        sp->trail_mgr.turn_tick = tick;
        sp->trail_mgr.loop_tick = tick;
    }
    const struct trail_point *prev = &sp->trail[((sp->trail_head - 16u) & 0x0FF0u) >> 4];
    int16_t d = (int16_t)((uint16_t)pl->b.rot_z - (uint16_t)prev->cp_rot);
    int16_t turn = (d >= 0x0400) ? 1 : (d > -0x0400) ? 0 : -1;
    if (sp->trail_mgr.turn != turn) {
        if (sp->trail_mgr.turn != 0) {
            if (turn != 0) {
                sp->trail_mgr.loop_tick = tick;
                sp->trail_mgr.turn_was = turn;
            } else {
                sp->trail_mgr.turn_tick = tick;
            }
        } else if (sp->trail_mgr.turn_was != turn) {
            sp->trail_mgr.loop_tick = sp->trail_mgr.turn_tick;
            sp->trail_mgr.turn_was = turn;
        }
    }
    sp->trail_mgr.turn = turn;
}

/* func_06017F80, the trail manager: records where NiGHTS is, follows its
 * roll and looks for paraloops. The ribbon NiGHTS' hands leave
 * (D_060F6DF8) and the dash sparkles are drawing; the two-handed ribbon
 * (.L06018318, while D_060FFE70 > 0) is not ported: nothing in the demos
 * sets it. */
static void trail_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)obj;
    struct stage_play *sp = user;
    struct obj_node *pl = sp->pl_obj;
    if (pl->b.work0[6] != 0) {
        sp->pl.dash_timer = 0;
    }
    sp->trail_head = (uint16_t)((sp->trail_head + 16u) & 0x0FF0u);
    struct trail_point *tp = &sp->trail[sp->trail_head >> 4];
    tp->x = pl->b.x;
    tp->y = pl->b.y;
    tp->z = pl->b.z;
    tp->cp_rot = ((uint32_t)pl->b.course_pos & 0xFFFF0000u) | (uint16_t)pl->b.rot_z;
    /* The player's light flashes while it dashes. */
    if (sp->gs.freeze == 0 && sp->pl.dash_timer != 0) {
        light_request(&sp->light, 0, 1, 100);
    }
    /* pl+7 & 0x70: the children's forms. */
    int nights = (pl->b.work0[7] & 0x70u) == 0u;
    if (sp->gs.freeze == 0 && (sp->gs.stage == 7 || nights) &&
        (sp->gs.tick_count & 1u) == 0u) {
        trail_follow_turn(sp);
    }
    if ((sp->gs.stage & 1u) || nights) {
        trail_find_loop(sp, sys);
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
        if (sp->opening_done != 0 && sp->mare != 0) {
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
    case 1: /* func_060347B4: return to Palace */
        sp->nightmaren.state = 4;
        return;
    case 4: /* func_060347D0: flying back to Palace */
        return;
    case 2: /* func_060345FA: orbiting player_obj, aiming GBR_LIGHT2_DIR */
        {
            sp->nightmaren.speed_w = 0x0500;
            int16_t cap = (sp->gs.game_mode == 0) ? 0x0080 : 0x0100;
            int16_t rx = (int16_t)(sp->nightmaren.rot_x + 2);
            sp->nightmaren.rot_x = (rx >= cap) ? cap : rx;
            int32_t r = sp->nightmaren.orbit_r;
            if (r > 0x00200000) {
                r -= 0x4000;
            } else if (r < 0x00200000) {
                r += 0x4000;
            }
            sp->nightmaren.orbit_r = r;
            const struct obj_node *pl = sp->pl_obj;
            struct orbit o = { &sp->nightmaren.ang0, &sp->nightmaren.ang1,
                               &sp->nightmaren.ang2, &sp->nightmaren.x,
                               &sp->nightmaren.y, &sp->nightmaren.z };
            orbit_step(&o, (int32_t)((uint32_t)r >> 16), pl->b.x, pl->b.y, pl->b.z);
            unit_vector(pl->b.x - sp->nightmaren.x, pl->b.y - sp->nightmaren.y,
                        pl->b.z - sp->nightmaren.z, sp->light2_dir);
        }
        return;
    case 6: /* .L06034726 / func_06034772: freed Ideya flying back to player */
        {
            int16_t sw = (int16_t)(sp->nightmaren.speed_w + 16);
            sp->nightmaren.speed_w = (sw > 0x2000) ? 0x2000 : sw;
            int16_t cap = (sp->gs.game_mode == 0) ? 0x0080 : 0x0100;
            int16_t rx = (int16_t)(sp->nightmaren.rot_x + 2);
            sp->nightmaren.rot_x = (rx >= cap) ? cap : rx;
            int32_t r = sp->nightmaren.orbit_r;
            if (r > 0) {
                r -= 0x4000;
            } else if (r < 0) {
                r += 0x4000;
            }
            sp->nightmaren.orbit_r = r;
            sp->nightmaren.target_x = sp->pl_obj->b.x;
            sp->nightmaren.target_y = sp->pl_obj->b.y;
            sp->nightmaren.target_z = sp->pl_obj->b.z;
            nightmaren_launch(sp);
            if (sp->nightmaren.dist_rem <= 0) {
                sfx_play(4, 1, 31);     /* 0x06034796 */
                sp->nightmaren.state = 2;
            }
        }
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

                spawn_capture(sp, 0);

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

static void stage_init(struct stage_play *sp, const struct stage_files *f,
                       uint8_t stage, int loading_frames, int live)
{
    memset(sp, 0, sizeof(*sp));
    struct game_state *gs = &sp->gs;
    game_init(gs);
    gs->stage = stage;
    gs->user = sp;
    if (live)
        sp->live.status = LIVE_FLYING;
    else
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
    unsigned high_regions = sp->mem.n;
    gmem_add(&sp->mem, 0x00280000u, f->pltex, f->pltex_size);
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
    /* The viewer skips the title artwork. Run its descriptor list before
     * the stage program occupies the same addresses as those pixels. */
    tex_load_dream_name(&sp->tex, stage);
    sp->mem.n = high_regions;
    gmem_add(&sp->mem, PRG_OVERLAY_BASE, f->prg, f->prg_size);
    high_regions = sp->mem.n;
    /* load_dream_data reuses the same low RAM as PLTEX. The landscape
     * replaces those files once the stage textures are in VDP1 VRAM. */
    if (f->rd && f->pcom) {
        gmem_add(&sp->mem, 0x00200010u, f->rd, f->rd_size);
        gmem_add(&sp->mem, 0x00270000u, f->pcom, f->pcom_size);
        tex_load_stage(&sp->tex, stage, sp->fog_r | sp->fog_g | sp->fog_b);
        sp->mem.n = high_regions;
    }
    gmem_add(&sp->mem, 0x00280000u, f->pltex, f->pltex_size);
    gmem_add(&sp->mem, 0x00200000u, f->grd, f->grd_size);
    if (live) tex_load_shading(&sp->tex, stage);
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
    spawn_init(&sp->spawn, f->nights, f->nights_size, f->prg, f->prg_size, stage,
               stage_spawn_bind, sp);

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
    sp->pw.push_vx = &sp->push_vx;
    sp->pw.push_vy = &sp->push_vy;
    sp->pw.touch = &sp->touch;
    sp->cw.ground = &sp->ground;
    sp->cw.nights = f->nights;
    sp->cw.nights_size = f->nights_size;
    sp->cw.stage = stage;
    sp->cw.demo_mode = gs->demo_mode;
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

    for (int i = 0; i < 256; i++) {
        sp->trail[i].x = sp->pl_obj->b.x;
        sp->trail[i].y = sp->pl_obj->b.y;
        sp->trail[i].z = sp->pl_obj->b.z;
        sp->trail[i].cp_rot = ((uint32_t)sp->pl_obj->b.course_pos & 0xFFFF0000u) |
                              (uint16_t)sp->pl_obj->b.rot_z;
    }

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
    if (!live) {
        n = obj_alloc(&gs->objs, OBJ_LIST_MANAGER, &failed);
        n->handler = opening_handler;
        n->handler_id = 0x060324F8u;
    }
    if (stage == 8) {
        n = obj_alloc(&gs->objs, OBJ_LIST_STAGE, &failed);
        n->handler = rubber_floor_handler;
        n->handler_id = 0x060BF244u;
    }
    /* Stage spawner (func_06011538 / func_0601158C) on obj_list_effect. */
    n = obj_alloc(&gs->objs, OBJ_LIST_EFFECT, &failed);
    n->handler = spawner_handler;
    n->handler_id = 0x06011538u;
    if (stage == 8) {
        n = obj_alloc(&gs->objs, OBJ_LIST_EFFECT, &failed);
        n->handler = rubber_ripple_handler;
        n->handler_id = 0x060BF584u;
    }
    if (stage == 10) {
        n = obj_alloc(&gs->objs, OBJ_LIST_EFFECT, &failed);
        n->handler = magnet_mgr_handler;
        n->handler_id = 0x060BC4E4u;
    }
    if (!live) {
        n = obj_alloc(&gs->objs, OBJ_LIST_EFFECT, &failed);
        n->handler = ideya_handler;
        n->handler_id = 0x06033246u;
    }
}

void stage_demo_init(struct stage_play *sp, const struct stage_files *f,
                     uint8_t stage, int loading_frames)
{
    stage_init(sp, f, stage, loading_frames, 0);
}

/* Enter the first mare at its palace, with the opening's capture already
 * in place. The palace's course and height vary with the dream. */
int stage_start_live(struct stage_play *sp, const struct stage_files *files, uint8_t stage)
{
    if ((stage & 1) || stage > 10) return 0;
    stage_init(sp, files, stage, 20, 1);
    struct spawn_sys *ss = &sp->spawn;
    const uint8_t *palace = NULL;
    for (unsigned i = 0; i < ss->count; ++i) {
        const uint8_t *rec = stage_mem(sp, ss->place_table_addr + i * 16, 16);
        if (!rec) return 0;
        const uint8_t *type = stage_mem(sp, ss->type_table_addr + rec[0] * 16, 16);
        if (type && be32(type) == 0x0603D8A0u) {
            palace = rec;
            break;
        }
    }
    if (!palace || !spawn_capture(sp, 0)) return 0;
    struct obj_node *pl = sp->pl_obj;
    int32_t y = ((int16_t)be16(palace + 4) - 80) * 65536;
    player_enter_flight(&sp->pl, pl, &sp->pw, (int16_t)be16(palace + 14) * 65536,
                        (int8_t)palace[1], y);
    path_place_obj(&sp->path, pl);
    sp->dualized = -1;
    sp->opening_done = 1;
    sp->nightmaren.state = 9;
    sp->nightmaren.rot_x = 0x100;
    sp->cam.dist = 0x100;
    sp->cam.track_y = sp->cam.aim_y = sp->cam.smoothed_y = y;
    sp->cam.aim_x = pl->b.x;
    sp->cam.aim_z = pl->b.z;
    sp->cam.yaw_speed = 0x200;
    sp->cam.yaw = pl->b.rot_y;
    sp->gs.time_left = 120 * 60;
    for (int i = 0; i < 256; ++i)
        sp->trail[i] = (struct trail_point){pl->b.x, y, pl->b.z, (uint32_t)pl->b.course_pos};
    cam_handler(&sp->gs.objs, sp->cam_obj, sp);
    return 1;
}

void stage_render_ctx(const struct stage_play *sp, struct model_render_ctx *ctx)
{
    *ctx = (struct model_render_ctx){
        .focal = 0x100, .far_clip = sp->far_clip, .far_clip_obj = sp->far_clip,
        .fog_near = sp->fog_near, .fog_scale = sp->fog_scale,
        .fog_r = sp->fog_r, .fog_g = sp->fog_g, .fog_b = sp->fog_b, .stage = sp->gs.stage,
        .model_tex_table = sp->tex.model, .model_tex_count = sp->tex.n_model,
        .dyn_tex_slots = sp->live.slots, .dyn_tex_count = sizeof(sp->live.slots) / sizeof(sp->live.slots[0]),
    };
}

void stage_tick(struct stage_play *sp)
{
    /* lbl_060167D0: swap the solid-box double buffer for this frame. */
    sp->ground.n_solids = sp->next_n_solids;
    if (sp->next_n_solids != 0u) {
        memcpy(sp->ground.solids, sp->next_solids,
               (size_t)sp->next_n_solids * sizeof(struct ground_box));
    }
    sp->next_n_solids = 0;
    tex_animate_chips(&sp->tex, sp->gs.tick_count);
    game_frame(&sp->gs);
    sp->gs.draw_pass ^= 1u;
}
