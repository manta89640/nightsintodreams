/* A normal stage for live flight or recorded input, as the stage loader
 * (game mode 13, func_0602E51E and lbl_0602E6E4) leaves it, and its 60 Hz
 * ticks (game_frame) with the objects this port has: the camera, the player,
 * and the dream's opening sequence and trail manager's effects on them.
 */
#ifndef PORT_COMMON_STAGE_H
#define PORT_COMMON_STAGE_H

#include <stdint.h>

#include "alife.h"
#include "boss.h"
#include "camera.h"
#include "fade.h"
#include "game.h"
#include "ground.h"
#include "landscape.h"
#include "light.h"
#include "live.h"
#include "tex.h"
#include "mtx.h"
#include "obj.h"
#include "player.h"
#include "player_draw.h"
#include "sfx_near.h"
#include "spawn.h"
#include "terrain.h"

/* One-based sprite texture IDs in the star and chip frame tables. */
#define ITEM_TEX_FIRST 99
#define ITEM_TEX_LAST 112

/* The game files a stage needs, as loaded. */
struct stage_files {
    const uint8_t *nights;   /* 0NIGHTS, at 0x06004000 */
    uint32_t nights_size;
    const uint8_t *prg;      /* PRG*P.BIN, at 0x060B0000 */
    uint32_t prg_size;
    const uint8_t *grd;      /* GRD*.BIN, at 0x00200000 */
    uint8_t *grd_mut;        /* writable copy of GRD*.BIN for stages that deform it (Rubber) */
    uint32_t grd_size;
    const uint8_t *rd;       /* RD*P.BIN, at 0x00200010 during texture loading */
    uint32_t rd_size;
    const uint8_t *pcom;     /* PCOM.BIN, at 0x00270000 during texture loading */
    uint32_t pcom_size;
    const uint8_t *rd_hdr;   /* RD*PH.BIN, at 0x06098000 */
    uint32_t rd_hdr_size;
    const uint8_t *pcomh;    /* PCOMH.BIN, at 0x06080000 */
    uint32_t pcomh_size;
    const uint8_t *pltex;    /* PLTEX.BIN, at 0x00280000 */
    uint32_t pltex_size;
    uint8_t *vdp1_vram;      /* the caller's VDP1 VRAM image for the textures, or NULL */
    const uint8_t *plmot;    /* PLMOT.BIN */
    uint32_t plmot_size;
    const uint8_t *demo;     /* DEMO*.BIN */
    uint32_t demo_size;
    const uint8_t *al;       /* AL*P.BIN, at 0x06080000 before PCOMH; or NULL: no Nightopians */
    uint32_t al_size;
};

/* player_trail: where NiGHTS has been, a point a tick. */
struct trail_point {
    int32_t x, y, z;
    uint32_t cp_rot;   /* +12: course_pos >> 16, then rot_z; a solid object
                          pushing NiGHTS stores the whole course_pos here */
};

/* D_0601A764: the score popups' 16 sprite sets, which the game writes in place. */
#define POPUP_TEXT_ADDR 0x0601A764u
#define GATE_DIGITS_ADDR 0x06044730u
/* The one shape all posts, and the one all boxes, write their size into. */
#define POST_SHAPES_ADDR 0x06044588u
#define BOX_SHAPES_ADDR 0x060446ACu
#define POPUP_TEXT_SIZE (32 + 16 * 162)

enum mare_event { MARE_CHIPS_GIVEN = 1, MARE_CAPTURE_BROKEN = 2, MARE_DONE = 4 };

/* The points and the link (play_state, 0x060FFE50, and after). */
struct score_state {
    uint32_t points;         /* 0x060FFE90 */
    int16_t links;           /* play_state+14 */
    int8_t link_time;        /* play_state+2: ticks left to go on with the link */
    int8_t popup_delay;      /* play_state+1: when the next popup may start */
    uint8_t popup;           /* play_state+0: its sprite set */
    uint8_t event;           /* play_state+10: what the mare came to last tick, enum mare_event */
    uint32_t mare_points[4]; /* 0x060FFE98 */
    uint8_t bonus_time;      /* GBR+108 bit 7: the Capture is broken, and points count double */
    uint8_t popup_text[POPUP_TEXT_SIZE];
};

/* Soft Museum's floor (PRG5P 0x060BF224): under the child, still, just left, rising, flat
 * and sinking again; struck when NiGHTS has bounced off something. */
enum museum_floor { FLOOR_STILL, FLOOR_LEFT, FLOOR_RISING, FLOOR_FLAT, FLOOR_SINKING, FLOOR_STRUCK };
#define WOBBLERS 5           /* sorts of wobbling props */
#define WOBBLER_POINTS 49

struct stage_play {
    struct game_state gs;
    struct live_state live;
    struct score_state score;
    struct sfx_near near;
    struct player_state pl;
    struct cam_state cam;
    struct path_table path;
    struct ground ground;
    struct player_world pw;
    struct cam_world cw;
    struct obj_node *pl_obj;
    struct obj_node *cam_obj;
    struct mtx_stack ms;
    struct gmem mem;         /* the model data and morph buffers at their game addresses */
    struct anim_morph morph; /* NiGHTS' morph buffers, shared by both NiGHTS */
    /* Set by the caller to draw the bodies and stage sprites on draw ticks. */
    struct player_draw_target *draw;
    struct light_mgr light;  /* func_0604E2B8 */
    struct tex_state tex;    /* textures in VDP1 VRAM and their tables */
    /* The view as each stage overlay's init sets it (PRG3P 0x060B0080, ...). */
    int32_t far_clip;        /* GBR_FAR_CLIP_OBJ, GBR_FAR_CLIP */
    int16_t fog_near;        /* GBR_FOG_NEAR */
    int16_t fog_scale;       /* GBR_FOG_SCALE */
    uint16_t fog_r, fog_g, fog_b; /* GBR_FOG_R/G/B */
    int32_t light2_dir[3];   /* GBR_LIGHT2_DIR: set by Nightmaren #0 as it follows the player */
    uint8_t stage_lights_on; /* the overlay's per-tick code runs from the second tick */
    struct {                 /* Nightmaren #0 (func_060344F0, index 0) */
        uint8_t state;
        int32_t orbit_r;     /* obj+72: 16.16 */
        uint16_t ang0, ang1, ang2; /* obj+64..68 */
        int32_t x, y, z;
    } nm0;
    struct {                 /* NiGHTS waiting in the Ideya Palace (player_obj_p2) */
        struct obj_node *obj;
        struct player_state ps; /* work blocks D_06021B8C, D_06021BCC; pose D_06021C0C */
        uint8_t step;        /* its handler: 0 func_060221B0, 1 func_06022208, 2 waiting */
        uint8_t wake;        /* r12+40: its reaction to the child (P2_*) */
    } p2;
    struct obj_node *palace; /* D_060F30F4: the Ideya Palace while it is spawned */
    struct terrain_state terrain;
    struct land land;
    struct spawn_sys spawn;
    struct ground_box next_solids[GROUND_MAX_BOXES];
    uint8_t next_n_solids;
    struct trail_point trail[256]; /* player_trail (0x060F1000) */
    uint16_t trail_head;     /* player_trail_head: byte offset (step 16, mask 0x0FF0) */
    struct {                 /* the trail manager's fields (func_06017F80) */
        int16_t turn_was;    /* obj+18: the last way NiGHTS rolled */
        int16_t turn;        /* obj+20: which way NiGHTS is rolling: -1, 0, 1 */
        int32_t turn_tick;   /* obj+32: when NiGHTS last stopped rolling */
        int32_t loop_tick;   /* obj+36: where a paraloop may start, or -1 */
    } trail_mgr;
    struct obj_node *paraloop; /* D_060F3090: the latest paraloop */
    int8_t paraloop_live;    /* D_060F30EC: -1 the frame a paraloop forms */
    int16_t paraloop_bigger; /* play_state+12: paraloops count 1.5 times as big */
    const uint8_t *prg;      /* PRG*P.BIN, at 0x060B0000 */
    uint32_t prg_size;
    struct {                 /* Soft Museum: what its floor does (museum.c) */
        uint8_t state;       /* FLOOR_* */
        uint8_t ripples;     /* how many are going (PRG5P 0x060BF228) */
        uint8_t trick;       /* NiGHTS has bounced: 1, off a slanted edge 2 (0x060BED40) */
        uint32_t tricks_done; /* a bit for each trick motion of these bounces (0x060BF1A8) */
        int16_t x, amp, z;   /* where it bends and how far, for terrain_rubber_step */
        uint16_t grid;       /* 1: the ceiling, not the floor */
    } rubber;
    struct {                 /* its wobbling props (0x060BE450) */
        uint8_t busy;        /* something else has bent this tick */
        uint8_t sort;        /* whose turn it is, or was last */
        uint8_t points[WOBBLER_POINTS * 12];    /* 0x060F54F8: the model as last bent, by whichever sort */
        uint8_t about[WOBBLERS]; /* props of this sort are about */
        uint8_t wait[WOBBLERS];  /* ticks until its turn */
    } wobble;
    uint8_t opening_state;   /* the dream's opening (func_060324F8 on) */
    int16_t opening_timer;
    int16_t opening_signal;  /* D_060329D2: -1 Ideya gone, -2 cutscene done */
    int16_t opening_done;    /* D_060329D4: 1 once opening cutscene ends */
    int8_t dualized;         /* play_state[9]: 0 child, -1 NiGHTS, 1 capture broken */
    uint8_t stars_held;      /* play_state[6]: yellow stars collected */
    uint8_t struck;          /* the ground has hurt the child this tick */
    uint8_t sparkle;         /* the player's wish for a spawn_burst: its ticks */
    uint8_t box_shapes[28];
    uint8_t gate_digits[64]; /* D_06044730: a number gate's count, as a sprite */
    struct colour_offsets colour;   /* GBR+498: what fades and flashes add to the picture */
    uint8_t switches[8];     /* D_06043AB8: what each switch has done, 0 or 4; stage 10's magnets turn by [1] */
    uint8_t flower_bursts[8]; /* PRG4P 0x060BD55C: how often each switch's flowers have burst */
    int32_t flower_pose;     /* how open the flower that last moved is (its points, 0x060F54F8) */
    uint32_t switch_tick;    /* D_06043AB4: when a switch last glowed */
    uint8_t dash_stock;      /* play_state[7]: boost bars available */
    uint8_t chips_held;      /* play_state[8]: blue chips held */
    int32_t chips_needed;    /* chips_needed: blue chips left for this mare */
    int32_t push_vx;         /* GBR_PUSH_VX (0x240) */
    int32_t push_vy;         /* GBR_PUSH_VY (0x244) */
    struct touch_list touch; /* D_060FB7F8 */
    struct alife_state alife;
    uint8_t plain_enemies;   /* fewer enemy animations: the DSi's texture memory hasn't room for all */
    int8_t mare;             /* play_state[4] (D_060FFE50): the mare being played */
    int8_t mares_done;       /* play_state[3]: how many are done: 4 at the dream's end */
    uint8_t hopper_calm;     /* PRG2P D_060BD01C: Snow's snowmen stop throwing */
    uint32_t rng;            /* GBR+752: LCG RNG */
    uint32_t rand_state;     /* math_rand's (0x060FFEF4) */
    const uint8_t *nights;   /* 0NIGHTS, at 0x06004000 */
    uint32_t nights_size;
    struct {                 /* the four Ideya taken from the child */
        uint8_t phase;       /* 0 none, then the handler's steps */
        int16_t delay;
        int16_t angle;       /* obj+12 */
        int16_t yaw;         /* obj+24 */
        int32_t x, y, z;     /* obj+48..56 */
        int32_t radius;      /* obj+60: distance from child, or target y */
        int32_t speed;       /* obj+32 */
    } ideya[4];
    struct {                 /* Nightmaren #1 (D_060F30B0, func_060344F0) */
        uint8_t mgr_mask;    /* D_060F30A8[0]+0 */
        int8_t mgr_cmd;      /* D_060F30A8[0]+1 */
        int32_t target_x, target_y, target_z; /* manager+16..24 (slot 1) */
        int8_t state;        /* obj+1 */
        int16_t rot_x;       /* obj+22 */
        int32_t vx, vy, vz;  /* obj+32..40 */
        int32_t x, y, z;     /* obj+48..56 */
        int32_t dist_rem;    /* obj+60 */
        uint16_t ang0, ang1, ang2; /* obj+64..68 */
        int16_t speed_w;     /* obj+70 */
        int32_t orbit_r;     /* obj+72 */
    } nightmaren;
    struct {                 /* the Capture's parts as last posed (0x060F48F8); its petals share them */
        uint32_t poses;
        int32_t at;
    } capture_pose;
    struct {                 /* the boosters' one shape */
        struct obj_node *obj;   /* what moves it (D_06040538) */
        int32_t shape;       /* as last posed (0x060F4EA4): a place in its row of poses, 16.16 */
        uint8_t shaped;
    } booster;
    struct {                 /* Magnet manager (PRG6P 0x060BC4B4..0x060BC612) */
        uint8_t state;       /* 0=idle 0x060BC50C, 1=turn 0x060BC51C, 2=hold 0x060BC580, 3=return 0x060BC5B4 */
        int16_t target;      /* 0x060BC4B8 */
        int16_t timer;       /* 0x060BC4BA */
    } mag;
    struct boss_play boss;   /* the boss stages (boss.c) */
    uint8_t grab_busy;       /* D_060FF12C: a Magnet grabber holds NiGHTS */
    struct {                 /* the end of the night (night.c) */
        struct obj_node *clock;
        uint8_t chips_seen;  /* D_06034EC4: the chips held, as the clock last saw */
        uint8_t ending;      /* ticks until it is over, once it is lost */
        uint8_t over;
        uint8_t fallen;      /* the time ran out: the player is the child until back in the palace */
    } night;
};

/* Loads stage (0, 2, ..., 10) for its demo. While the game loads, the
 * camera and player run loading_frames frames (as many as VBlanks pass:
 * the CD's speed decides). */
void stage_demo_init(struct stage_play *sp, const struct stage_files *f,
                     uint8_t stage, int loading_frames);

/* Set the projection, fog and texture table for the stage's draw target. */
void stage_render_ctx(const struct stage_play *sp, struct model_render_ctx *ctx);

/* Validate a stage sprite frame and optionally visit its textures. */
const uint8_t *stage_sprite_frame(const struct stage_play *sp, uint32_t gfx, unsigned frame,
                                  void (*visit)(const struct tex_entry *));

/* One 60 Hz tick (game_frame). */
void stage_tick(struct stage_play *sp);
/* The points of all the mares so far. */
uint32_t score_total(const struct stage_play *sp);

#endif
