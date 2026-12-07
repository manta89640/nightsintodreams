/* Exact integer C port of game_mode_play (0x0602F104), game_frame (0x0602F266),
 * and DEMO input replay (func_0602FD70) in asm/game/0602F104.s.
 */
#include "game.h"

#include <stddef.h>
#include <string.h>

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

/* Mirrors func_0602FD70 (.L0602FDEC .. .L0602FF16) playback path. */
void game_demo_step(struct game_state *gs)
{
    struct demo_replay *d = &gs->demo;
    if (!d->buf || d->mode == 0) {
        return;
    }
    if (d->mode >= 0 && (d->mode & 1) == 0) {
        /* Recording mode (not playback). */
        return;
    }
    if (d->pos + 14u > d->size) {
        return;
    }

    const uint8_t *r6 = d->buf + d->pos;
    uint16_t prev_held = (uint16_t)(((uint16_t)r6[1] << 8) | (uint16_t)(r6[2] & 0x7Fu));
    uint16_t held = (uint16_t)(((uint16_t)r6[8] << 8) | (uint16_t)(r6[9] & 0x7Fu));
    uint16_t trig = (uint16_t)(held & (uint16_t)(~prev_held));

    gs->pad1.held = held;
    gs->pad1.trig = trig;

    uint8_t ptype = r6[7];
    gs->pad1.pad_type = ptype;
    if (ptype == 7u) {
        gs->pad1.analog[0] = r6[10];
        gs->pad1.analog[1] = r6[11];
        gs->pad1.analog[2] = r6[12];
        gs->pad1.analog[3] = r6[13];
    } else if (ptype == 5u) {
        gs->pad1.analog[0] = r6[10];
        gs->pad1.analog[1] = r6[11];
        gs->pad1.analog[2] = r6[12];
    }

    uint32_t next_pos = d->pos + 7u;
    if (next_pos < DEMO_MAX_OFFSET && next_pos + 14u <= d->size) {
        d->pos = next_pos;
    }

    if (d->timer > 0u) {
        d->timer--;
        if (d->timer == 0u) {
            d->mode = 0;
            gs->demo_mode = 0;
            gs->next_game_mode = (int8_t)d->exit_mode;
        }
    }
}

void game_frame(struct game_state *gs)
{
    /* If paused (and not unpausing), only obj_list_pause runs (.L0602F5D6). */
    if (gs->paused != 0u) {
        obj_run_list(&gs->objs, OBJ_LIST_PAUSE, gs->user);
        if (gs->two_player != 0u) {
            gs->vdp1_ready = -1;
        }
        return;
    }

    /* Demo playback / input update (func_0602FD70). */
    game_demo_step(gs);

    if (gs->on_vdp1_begin) {
        gs->on_vdp1_begin(gs, gs->user);
    }

    /* Run the 5 active object lists in exact Saturn order (0602F4E8..0602F516). */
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

    /* Pass 0: logic-only tick (GBR_DRAW_PASS = 0). */
    gs->draw_pass = 0u;
    if (gs->two_player != 0u) {
        gs->player_idx = 0u;
    }
    game_frame(gs);

    /* Pass 1: logic + draw tick (GBR_DRAW_PASS = 1), unless already set. */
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
