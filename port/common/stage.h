/* A normal stage set up for an attract-mode demo, as the stage loader
 * (game mode 13, func_0602E51E and lbl_0602E6E4) leaves it, and its 60 Hz
 * ticks (game_frame) with the objects this port has: the camera, the player,
 * and the dream's opening sequence and trail manager's effects on them.
 */
#ifndef PORT_COMMON_STAGE_H
#define PORT_COMMON_STAGE_H

#include <stdint.h>

#include "camera.h"
#include "game.h"
#include "ground.h"
#include "mtx.h"
#include "obj.h"
#include "player.h"

/* The game files a stage needs, as loaded. */
struct stage_files {
    const uint8_t *nights;   /* 0NIGHTS, at 0x06004000 */
    uint32_t nights_size;
    const uint8_t *prg;      /* PRG*P.BIN, at 0x060B0000 */
    uint32_t prg_size;
    const uint8_t *grd;      /* GRD*.BIN, at 0x00200000 */
    uint32_t grd_size;
    const uint8_t *plmot;    /* PLMOT.BIN */
    uint32_t plmot_size;
    const uint8_t *demo;     /* DEMO*.BIN */
    uint32_t demo_size;
};

struct stage_play {
    struct game_state gs;
    struct player_state pl;
    struct cam_state cam;
    struct path_table path;
    struct ground ground;
    struct player_world pw;
    struct cam_world cw;
    struct obj_node *pl_obj;
    struct obj_node *cam_obj;
    struct mtx_stack ms;
    uint8_t opening_state;   /* the dream's opening (func_060324F8 on) */
    int16_t opening_timer;
    int16_t opening_signal;  /* D_060329D2: -1 once the last Ideya has flown off */
    struct {                 /* the four Ideya taken from the child */
        uint8_t phase;       /* 0 none, then the handler's steps */
        int16_t delay;
        int32_t radius;      /* distance from the child */
        int32_t speed;
    } ideya[4];
};

/* Loads stage (0, 2, ..., 10) for its demo. While the game loads, the
 * camera and player run loading_frames frames (as many as VBlanks pass:
 * the CD's speed decides). */
void stage_demo_init(struct stage_play *sp, const struct stage_files *f,
                     uint8_t stage, int loading_frames);

/* One 60 Hz tick (game_frame). */
void stage_demo_tick(struct stage_play *sp);

#endif
