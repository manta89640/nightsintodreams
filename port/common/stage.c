/* asm/game/0602E51C.s (stage loader), 06032444.s (the dream's opening),
 * 06017400.s (trail manager), 0602F104.s (game_frame). */
#include "stage.h"

#include <string.h>

#include "be.h"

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

static void cam_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play *sp = user;
    sp->cw.pad_trig = sp->gs.pad1.trig;
    cam_follow(&sp->cam, sp->pl_obj, &sp->cw, &sp->ms);
}

static void player_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    struct stage_play *sp = user;
    sp->pw.cam_yaw = sp->cam.yaw;
    player_update(&sp->pl, obj, &sp->pw);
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
    case 4:
        /* func_060329D6: once they are gone the camera watches from a fixed
         * point (D_06033928) and the child stays still. */
        if (sp->opening_signal == 0) {
            return;
        }
        cam->mode = 1;
        sp->pl.flags |= PLAYER_INPUT_LOCK;
        sp->opening_state = 5;
        return;
    default:
        /* func_06032A70 and on: not ported. */
        return;
    }
}

/* D_060338F0: how long each Ideya waits before flying at the child. */
static const int16_t ideya_delay[4] = { 0, 10, 20, 30 };

/* func_06033246 and on: each Ideya circles in to the child, knocks it back,
 * and flies off. Only their timing and the knock touch the player. */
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
                break;
            }
            sp->ideya[k].speed = -v;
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
                break;
            }
            if (k == 3) {
                sp->opening_signal = -1;
            }
            sp->ideya[k].phase = 5;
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

    sp->path.prg_buf = f->prg;
    sp->path.prg_size = f->prg_size;
    sp->path.prg_base = PRG_OVERLAY_BASE;
    sp->path.course_list_addr = path_stage_course_addr(stage);
    sp->ground.grd = f->grd;
    sp->ground.grd_size = f->grd_size;
    sp->ground.stage = stage;

    sp->pw.gs = gs;
    sp->pw.path = &sp->path;
    sp->pw.ground = &sp->ground;
    sp->pw.anim_dir = f->nights + (0x06029ED4u - 0x06004000u);
    sp->pw.plmot = f->plmot;
    sp->pw.plmot_size = f->plmot_size;
    sp->pw.nights = f->nights;
    sp->pw.nights_size = f->nights_size;
    sp->cw.ground = &sp->ground;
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
    n->handler = trail_handler;
    n->handler_id = 0x06017F80u;
    n = obj_alloc(&gs->objs, OBJ_LIST_MANAGER, &failed);
    n->handler = opening_handler;
    n->handler_id = 0x060324F8u;
    n = obj_alloc(&gs->objs, OBJ_LIST_EFFECT, &failed);
    n->handler = ideya_handler;
    n->handler_id = 0x06033246u;
}

void stage_demo_tick(struct stage_play *sp)
{
    game_frame(&sp->gs);
    sp->gs.draw_pass ^= 1u;
}
