# Frame Loop, Object System, and Demo Replay

This document covers the main loop (`src/game/06004000.s`), the object system (`src/game/0600CF6C.s`, `src/game/0600D1A0.s`, `include/game/obj.inc`), the gameplay frame order (`asm/game/0602F104.s`), and the attract-mode `DEMO*.BIN` input replay format.

---

## 1. Main Loop and `game_mode_table` (`0x06004214`)

`_start` (`src/game/06004000.s`) initializes High Work RAM, GBR (`0x060FFC00`), VDP1 list buffers, GFS, and the sound driver, sets `GBR_GAME_MODE = 14`, and enters `.Lmain_loop`. Each iteration checks the A+B+C+Start reset combo, dispatches `game_mode_table[GBR_GAME_MODE]`, and calls `file_server`.

| Mode | Handler | Role |
|---:|---|---|
| `0` | `lbl_0602E6E4` | Stage teardown / transition |
| `1` | `game_mode_play` (`0x0602F104`) | Active gameplay and attract-mode demos |
| `2`, `4`, `10` | `func_06044DEC` | Soft reset / title init |
| `3` | `func_0604510E` | Title screen |
| `5`, `7` | `func_060451FE` | Dream select / menu |
| `6` | `func_06033970` | Sub-mode transition |
| `8` | `func_0603C35C` | Mare/stage results |
| `9` | `func_06004260` | Reset/idle handler |
| `11` | `func_06046214` | Ranking / records |
| `12` | `func_060463C6` | Exit / logo screen |
| `13` | `func_0602E51E` | Stage loader & initializer |
| `14` | `func_0604C88E` | Boot / Sega logo |
| `15` | `run_end_program` | Ending overlay (`END.PRS`) |
| `16` | `run_movie_program` | FMV loader (`PRGMOVIE.PRS`) |
| `17` | `D_060506A4` | FMV playback |
| `18` | `func_0604DEA0` | Special transition |

---

## 2. Object System (`obj_pool`, `0x060D0000`)

Implemented in `src/game/0600CF6C.s` (`obj_init`, `obj_alloc`) and `src/game/0600D1A0.s` (`obj_free`, `obj_run_list`, `obj_free_list`, `obj_free_level_lists`, `obj_free_load_lists`, `obj_move_to_list`, `obj_chain_alloc`, `obj_chain_free`).

- **Pool:** `OBJ_POOL_COUNT = 384` nodes of `NODE_SIZE = 96` bytes (`0x060D0000`–`0x060D8FFF`).
- **Node header (16 bytes, negative offsets from `r1 = body`):**
  - `+0` (`NODE_NEXT`): pointer to next node, or list terminator `0, -8, -16, ..., -56` (negated offset of the list from `obj_list_core`, so `cmp/pl` distinguishes a live node from end-of-list).
  - `+4` (`NODE_PREV`): pointer to previous node, or to the 8-byte list head (`obj_list_*`).
  - `+8` (`NODE_SPAWN_SLOT`, `OBJ_SPAWN_SLOT = -8`): pointer to level placement spawn record, or `0`.
  - `+12` (`NODE_HANDLER`, `OBJ_HANDLER = -4`): handler function pointer called each tick with `r1 = node + 16`.
- **Object body (80 bytes, `OBJ_BODY_SIZE`):** Standard fields sit at offsets `14..63` (`anim_index`, `anim_timer`, `color`, `frame`, `rot_x/y/z`, `gouraud`, `draw_flags`, `course`, `vx/vy/vz`, `gfx`, `x/y/z`, `course_pos`); `0..13` and `64..79` are type-specific work fields.
- **8 Doubly-linked lists (`0x060FFFA0`–`0x060FFFDF`):**
  0. `obj_list_core` (`0x060FFFA0`) — player, camera, terrain/core actors
  1. `obj_list_manager` (`0x060FFFA8`) — stage managers, spawners, HUD controllers
  2. `obj_list_stage` (`0x060FFFB0`) — stage objects (rings, chips, Ideya Capture, enemies, Nightopians)
  3. `obj_list_effect` (`0x060FFFB8`) — particles, popups, fades
  4. `obj_list_unused` (`0x060FFFC0`)
  5. `obj_list_pause` (`0x060FFFC8`) — pause/debug menu objects (only list that runs while paused)
  6. `obj_list_load_task` (`0x060FFFD0`) — loading tasks (run from VBlank while `GBR_LOADING != 0`)
  7. `obj_list_load_scene` (`0x060FFFD8`) — loading screen scene
- **Self-free safety in `obj_run_list` (`0x0600D1F8`):** Before calling a handler, `r1` is saved on the stack and restored if the handler modified it. After the call, if `node == obj_free_head` (the handler freed itself via `obj_free`), `obj_run_list` steps via `node->prev->next` instead of `node->next` (which now points into the free list).
- **Pool exhaustion:** `obj_alloc` returns `obj_dummy_node` (`0x0600D140`) with `T = 1`; `obj_chain_alloc` returns `obj_chain_dummy_node` (`0x0600D340`) with `T = 1`.
- **Legacy `obj_chain_free` quirk (`0x0600D3A0`):** Splices the entire singly-linked chain back onto `obj_free_head`, but decrements `obj_count` by only `1`.

---

## 3. Per-Frame Execution Order (`game_mode_play` & `game_frame`)

Normal gameplay runs logic at **60 Hz** and rendering at **30 Hz** by executing `game_frame` (`0x0602F266`) **twice** inside each `game_mode_play` (`0x0602F104`) iteration:

1. Read controller input (`func_0602FD1C`), wait for VBlank (`sys_wait_vblank`) until `GBR_LAG_COUNT == 0`.
2. Advance `GBR_TICK_MOD5 = (GBR_TICK_MOD5 + 1) % 5`.
3. **Pass 0 (`GBR_DRAW_PASS = 0`, logic-only tick):**
   - In 1P mode, `game_frame` patches the first word of 8 draw routines (`poly_draw_model`, `poly_draw_model_color`, `D_0601F4AE`, `func_060213DA`, `func_06020578`, `spr_draw_obj`, `spr_draw_billboard_unscaled`, `spr_draw_billboard`) to `rts` (`0x000B`) so object handlers execute logic without emitting VDP1 commands.
   - Runs `func_0602FD70` (DEMO input replay / recording), `vdp1_cmdlist_begin`, then `obj_run_list` on `core`, `manager`, `stage`, `effect`, `pause` in that exact order.
   - Increments `GBR_TICK_COUNT`; if `GBR_FREEZE == 0`, increments `GBR_PLAY_TIME` and decrements `GBR_TIME_LEFT` (floored at 0; at `0x0294 = 660` ticks in normal stages, spawns the time-warning object `func_0602F644`).
   - Skips `vdp1_cmdlist_end` on pass 0 in 1P mode.
4. Wait for slave SH-2 (`func_0602F23E`) and read input again (`func_0602FD1C`).
5. **Pass 1 (`GBR_DRAW_PASS = 1`, logic + draw tick):**
   - Patches the 8 draw routines back to `nop` (`0x0009`).
   - Runs `game_frame` a second time, then calls `vdp1_cmdlist_end` and sets `GBR_VDP1_READY = -1`.
6. Queues terrain/VDP1 DMAs, runs `func_0602F74C`, waits VBlank, and applies `next_game_mode` to `GBR_GAME_MODE` if `>= 0`.

While `GBR_PAUSED != 0`, `game_frame` skips input replay, timers, and lists 0..4, running only `obj_list_pause`.

---

## 4. Attract-Mode Demo Recordings (`DEMO00`–`DEMO11.BIN`)

- Loaded to `0x06073000` (36,864 bytes = `0x9000` bytes; playback stops advancing at `0x0607BFF2`).
- Even-numbered files (`DEMO00, 02, 04, 06, 08, 10`) are normal stages (Alps, Snow, Forest, Ocean, Rubber, Magnet); odd-numbered files are boss stages.
- Format read by `func_0602FD70` (`.L0602FDEC`, 7 bytes per 60 Hz tick):
  - `r6` starts at `0x06073000`; each tick reads previous buttons at `r6[1..2]` and current record at `r6[7..13]`, then advances `r6 += 7`:
    - `r6[7]`: peripheral type (`7` = 3D Control Pad analog, `5` = 3-byte analog, `4` = digital/steering).
    - `r6[8..9]`: `GBR_PAD1_HELD = (r6[8] << 8) | (r6[9] & 0x7F)`; `GBR_PAD1_TRIG = held & ~prev_held`.
    - `r6[10..13]`: analog bytes copied to `D_060D9050[12..15]` (stick X, stick Y, R trigger, L trigger; `0x80` = centered).

## What is and isn't verified

`tests/test_game_port.py` checks these against the original SH-2 code in `tools/sh2sys`, exactly:
the object system, demo input (`func_0602FD70`), the animation step and morphing, course paths
(`path_eval`, `path_place_obj`), `math_atan2` and angle stepping, flight velocity
(`func_06024612`) and the normal-stage chase camera (`func_06030344`).

`player_flight_step` is not verified. It joins those routines with steering, dash, course
advance and a height clamp written for the port, and the test's frame-by-frame replay joins the
SH-2 routines with the same glue in Python, from a made-up start. The game's own player update
(which decides all of that) hasn't been found or ported yet, so the replay is not a test of the
game's frame.
