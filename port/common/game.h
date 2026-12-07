/* Exact integer C port of the Saturn main mode dispatch and per-frame loop:
 * game_mode_table (0x06004214), game_mode_play (0x0602F104),
 * game_frame (0x0602F266), and DEMO input replay (func_0602FD70).
 */
#ifndef PORT_COMMON_GAME_H
#define PORT_COMMON_GAME_H

#include <stdint.h>

#include "obj.h"

#define GAME_MODE_COUNT 19

enum game_mode_id {
    GAME_MODE_STAGE_EXIT   = 0,  /* lbl_0602E6E4 */
    GAME_MODE_PLAY         = 1,  /* game_mode_play */
    GAME_MODE_SOFT_RESET   = 2,  /* func_06044DEC */
    GAME_MODE_TITLE        = 3,  /* func_0604510E */
    GAME_MODE_4            = 4,  /* func_06044DEC */
    GAME_MODE_SELECT       = 5,  /* func_060451FE */
    GAME_MODE_6            = 6,  /* func_06033970 */
    GAME_MODE_7            = 7,  /* func_060451FE */
    GAME_MODE_RESULTS      = 8,  /* func_0603C35C */
    GAME_MODE_9            = 9,  /* func_06004260 */
    GAME_MODE_10           = 10, /* func_06044DEC */
    GAME_MODE_11           = 11, /* func_06046214 */
    GAME_MODE_12           = 12, /* func_060463C6 */
    GAME_MODE_STAGE_LOAD   = 13, /* func_0602E51E */
    GAME_MODE_BOOT         = 14, /* func_0604C88E */
    GAME_MODE_ENDING       = 15, /* run_end_program */
    GAME_MODE_MOVIE_LOAD   = 16, /* run_movie_program */
    GAME_MODE_MOVIE_RUN    = 17, /* D_060506A4 */
    GAME_MODE_18           = 18, /* func_0604DEA0 */
};

/* Mirrors the controller + analog state at D_060D9050 and GBR pad words. */
struct pad_state {
    uint16_t held;      /* GBR_PAD1_HELD (+76) */
    uint16_t trig;      /* GBR_PAD1_TRIG (+78) */
    uint8_t pad_type;   /* D_060D9050+2: 7 = 3D Control Pad, 5/4 = digital/etc. */
    uint8_t analog[4];  /* D_060D9050+12..15: stick X, stick Y, R trigger, L trigger */
};

/* Mirrors DEMO replay state (D_060D9074..D_060D907E, buffer at 0x06073000). */
struct demo_replay {
    const uint8_t *buf; /* DEMO*.BIN bytes (36864 bytes, 7 bytes/tick) */
    uint32_t size;
    uint32_t pos;       /* byte offset into buf (advances +7 per tick) */
    int16_t mode;       /* D_060D9074: <0 or odd = playback, 0 = off */
    uint16_t timer;     /* D_060D9076: remaining demo ticks */
    uint8_t exit_mode;  /* D_060D907E: next_game_mode when demo ends */
};

struct game_state;

typedef void (*game_mode_fn)(struct game_state *gs);

/* Core per-frame game state mirrored from GBR (0x060FFC00). */
struct game_state {
    struct obj_sys objs;

    uint8_t game_mode;      /* GBR_GAME_MODE (+0x000) */
    int8_t next_game_mode;  /* GBR_NEXT_GAME_MODE (+0x398), -1 = none */
    uint32_t tick_count;    /* GBR_TICK_COUNT (+0x00C) */
    int32_t time_left;      /* GBR_TIME_LEFT (+0x010) */
    uint8_t stage;          /* GBR_STAGE (+0x014) */
    int8_t next_stage;      /* GBR_NEXT_STAGE (+0x015) */
    int8_t dream;           /* GBR_DREAM (+0x016) */
    uint16_t debug_flags;   /* GBR_DEBUG_FLAGS (+0x01C) */
    uint8_t player_idx;     /* GBR_PLAYER (+0x01F) */
    uint8_t pause_sub;      /* GBR_PAUSE_SUB (+0x024) */
    uint8_t timer_freeze;   /* GBR_TIMER_FREEZE (+0x026) */
    uint8_t two_player;     /* GBR_TWO_PLAYER (+0x03C) */
    int8_t vdp1_ready;      /* GBR_VDP1_READY (+0x03E) */
    int8_t freeze;          /* GBR_FREEZE (+0x03F) */
    uint16_t paused;        /* GBR_PAUSED (+0x046) */
    int8_t demo_mode;       /* GBR_DEMO_MODE (+0x06B) */
    uint8_t tick_mod5;      /* GBR_TICK_MOD5 (+0x06D) */
    uint8_t draw_pass;      /* GBR_DRAW_PASS (+0x06E): 0 = logic, 1 = logic+draw */
    int8_t pause_lock;      /* GBR_PAUSE_LOCK (+0x07F) */
    uint8_t debug_opts;     /* GBR_DEBUG_OPTS (+0x095) */
    uint32_t play_time;     /* GBR_PLAY_TIME (+0x2C8) */

    struct pad_state pad1;
    struct demo_replay demo;

    /* Optional hooks invoked by game_frame / game_mode_play. */
    void (*on_vdp1_begin)(struct game_state *gs, void *user);
    void (*on_vdp1_end)(struct game_state *gs, void *user);
    void (*on_time_warning)(struct game_state *gs, void *user);
    void *user;

    game_mode_fn mode_table[GAME_MODE_COUNT];
};

/* Initialize game_state, object system, and default mode_table. */
void game_init(struct game_state *gs);

/* Attach a DEMO*.BIN buffer for playback (mode = 1, pos = 0). */
void game_demo_start(struct game_state *gs, const uint8_t *buf, uint32_t size,
                     uint16_t timer);

/* Step DEMO replay by one tick (mirrors func_0602FD70 playback path).
 * Updates gs->pad1 (held, trig, pad_type, analog[0..3]) and advances demo.pos. */
void game_demo_step(struct game_state *gs);

/* Mirrors game_frame (0x0602F266): runs one 60Hz tick (demo step, VDP1 begin,
 * the 5 object lists core/manager/stage/effect/pause, tick/timer updates, and
 * VDP1 end when draw_pass != 0). */
void game_frame(struct game_state *gs);

/* Mirrors game_mode_play (0x0602F104): advances tick_mod5, runs pass 0
 * (draw_pass = 0) and pass 1 (draw_pass = 1), and applies next_game_mode. */
void game_mode_play(struct game_state *gs);

/* Dispatch one iteration of the main loop via gs->mode_table[gs->game_mode]. */
void game_step_mode(struct game_state *gs);

#endif
