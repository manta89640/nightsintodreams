/* Mode dispatch, frame loop and DEMO replay: asm/game/0602F104.s. */
#include "game.h"

#include <stddef.h>
#include <string.h>

/* The game loads demos at 0x06073000 and stops advancing at 0x0607BFF2. */
#define DEMO_MAX_OFFSET (0x0607BFF2u - 0x06073000u)

void game_init(struct game_state *gs)
{
    memset(gs, 0, sizeof(*gs));
    obj_init(&gs->objs);
    gs->game_mode = GAME_MODE_BOOT;
    gs->next_game_mode = -1;
    gs->next_stage = -1;
    gs->dream = -1;
    gs->debug_flags = 0x02A0u;
    gs->mode_table[GAME_MODE_PLAY] = game_mode_play;
}

void game_demo_start(struct game_state *gs, const uint8_t *buf, uint32_t size,
                     uint16_t timer)
{
    gs->demo.buf = buf;
    gs->demo.size = size;
    gs->demo.pos = 0;
    gs->demo.mode = 1;
    gs->demo.timer = timer;
    gs->demo.exit_mode = 0;
    gs->demo_mode = 1;
}

/* func_0602FD70, .L0602FDEC to .L0602FF16. */
void game_demo_step(struct game_state *gs)
{
    struct demo_replay *d = &gs->demo;
    if (!d->buf || d->mode == 0) {
        return;
    }
    if (d->mode >= 0 && (d->mode & 1) == 0) {
        return; /* recording, not playback */
    }
    if (d->pos + 14u > d->size) {
        return;
    }

    /* Each tick reads the previous record's buttons from rec[1..2] and its
     * own from rec[7..13]. */
    const uint8_t *rec = d->buf + d->pos;
    uint16_t prev_held = (uint16_t)(((uint16_t)rec[1] << 8) | (uint16_t)(rec[2] & 0x7Fu));
    uint16_t held = (uint16_t)(((uint16_t)rec[8] << 8) | (uint16_t)(rec[9] & 0x7Fu));
    uint16_t trig = (uint16_t)(held & (uint16_t)(~prev_held));

    gs->pad1.held = held;
    gs->pad1.trig = trig;

    uint8_t pad_type = rec[7];
    gs->pad1.pad_type = pad_type;
    if (pad_type == 7u) {
        gs->pad1.analog[0] = rec[10];
        gs->pad1.analog[1] = rec[11];
        gs->pad1.analog[2] = rec[12];
        gs->pad1.analog[3] = rec[13];
    } else if (pad_type == 5u) {
        gs->pad1.analog[0] = rec[10];
        gs->pad1.analog[1] = rec[11];
        gs->pad1.analog[2] = rec[12];
    }

    uint32_t next_pos = d->pos + 7u;
    if (next_pos < DEMO_MAX_OFFSET && next_pos + 14u <= d->size) {
        d->pos = next_pos;
    }

    if (d->timer > 0u) {
        d->timer--;
        if (d->timer == 0x81u && gs->on_demo_ending) {
            gs->on_demo_ending(gs, gs->user);
        }
        if (d->timer == 0u) {
            d->mode = 0;
            gs->demo_mode = 0;
            gs->next_game_mode = (int8_t)d->exit_mode;
        }
    }
}

void game_frame(struct game_state *gs)
{
    if (gs->paused != 0u) {
        obj_run_list(&gs->objs, OBJ_LIST_PAUSE, gs->user);
        if (gs->two_player != 0u) {
            gs->vdp1_ready = -1;
        }
        return;
    }

    game_demo_step(gs);

    if (gs->on_vdp1_begin) {
        gs->on_vdp1_begin(gs, gs->user);
    }

    obj_run_list(&gs->objs, OBJ_LIST_CORE, gs->user);
    obj_run_list(&gs->objs, OBJ_LIST_MANAGER, gs->user);
    obj_run_list(&gs->objs, OBJ_LIST_STAGE, gs->user);
    obj_run_list(&gs->objs, OBJ_LIST_EFFECT, gs->user);
    obj_run_list(&gs->objs, OBJ_LIST_PAUSE, gs->user);

    gs->tick_count++;

    if (gs->freeze == 0) {
        gs->play_time++;
        if ((gs->debug_flags & 1u) == 0u && gs->timer_freeze == 0u) {
            gs->time_left--;
            if (gs->time_left < 0) {
                gs->time_left = 0;
            }
            if ((gs->debug_opts & 1u) != 0u && gs->time_left < 0x1E) {
                gs->time_left = 0x1C20;
            }
            if ((gs->stage & 1u) == 0u && gs->time_left == 0x0294) {
                if (gs->on_time_warning) {
                    gs->on_time_warning(gs, gs->user);
                }
            }
        }
    }

    if (gs->two_player != 0u || gs->draw_pass != 0u) {
        if (gs->on_vdp1_end) {
            gs->on_vdp1_end(gs, gs->user);
        }
        gs->vdp1_ready = -1;
    }
}

void game_mode_play(struct game_state *gs)
{
    gs->tick_mod5++;
    if (gs->tick_mod5 > 4u) {
        gs->tick_mod5 = 0u;
    }

    gs->draw_pass = 0u;
    if (gs->two_player != 0u) {
        gs->player_idx = 0u;
    }
    game_frame(gs);

    /* Skipped if something in the first pass set draw_pass. */
    if (gs->draw_pass == 0u) {
        gs->draw_pass = 1u;
        if (gs->two_player != 0u) {
            gs->player_idx = 1u;
        }
        game_frame(gs);
    }

    if (gs->next_game_mode >= 0) {
        gs->game_mode = (uint8_t)gs->next_game_mode;
    }
}

void game_step_mode(struct game_state *gs)
{
    if (gs->game_mode < GAME_MODE_COUNT && gs->mode_table[gs->game_mode]) {
        gs->mode_table[gs->game_mode](gs);
    }
}
