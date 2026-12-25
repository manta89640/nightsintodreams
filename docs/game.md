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
| `6` | `func_06033970` | "Night Over" |
| `8` | `func_0603C35C` | The best scores on black (after a win they are over the demo, in mode 1) |
| `9` | `func_06004260` | Reset/idle handler |
| `11` | `func_06046214` | SEGA's logo, on the way back to the title |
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

## 5. An Attract-Mode Demo, Start to Finish

What the game does for a normal-stage demo (traced in `tools/sh2sys/stage.py`):

1. The title's demo timer (`func_060458E0`) sets `D_060D9074 = 1`, `GBR_DEMO_MODE = 1` and `GBR_NEXT_STAGE`. It loads the dream name (`func_0601ECE8`) before the FMV. Game mode 13 then runs the stage loader `func_0602E51E`.
2. The loader allocates the camera (handler `func_0602FF50`, then `func_06030344`) on `obj_list_core` and the player (`func_06021E2A`, then `func_060225E0`) on `obj_list_manager`, and runs the lists once. For a normal stage the player starts as the child (player mode 4, `func_060227D8`), input and movement locked.
3. `lbl_0602E6E4` moves both to `obj_list_load_scene`, loads the stage (`func_0602B5CC`: the DEMO file, PRG overlay, models, landscape), puts the child at the stage's start point (`0x0602C0F0`, table `D_0602C070`) and sets the time limit. Each VBlank-OUT during the load runs one frame of that list (`func_06004F24`), so the camera and child move for as many frames as the CD takes (20 in the emulator, where loads are instant).
4. Back on `obj_list_core`, game mode 1 plays. A manager (`func_060324F8`, then `func_06032874`) runs the dream's opening: for 128 ticks the child drops in while the camera pulls in, then input opens; 32 ticks later four Ideya come out (`func_06033246`), circle in, knock the child back one after another (ticks 226, 236, 246, 256) and fly off; the camera then watches a Nightmaren object (`func_060344F0`) from a fixed point (`func_060329D6`, camera mode 1, `func_060310C4`) for about 240 ticks. The child then walks to the Ideya Palace and turns into NiGHTS (player mode 0) between ticks 805 and 913, depending on the demo, and flies for the rest of the 3600 ticks.

## What is and isn't verified

`tests/test_game_port.py` checks these against the original SH-2 code in `tools/sh2sys`, exactly:
the object system, demo input (`func_0602FD70`), the animation step and morphing, course paths
(`path_eval`, `path_place_obj`), `math_atan2`, `math_dist2d` (`0x06007D4A`), and angle stepping,
flight velocity (`func_06024612`), the chase camera (`func_06030344`) and per-stage height curves
(`func_06031298`, `func_06031BA4`), the floor, ceiling and surface type under a point
(`func_0601030C`, `func_06010BA0`, and Snow's overhangs `func_06010348`, `func_06010BA4`), and the
`PRG*P.BIN` stage object placement loader and sliding-window spawner (`func_060111D0`,
`func_06011538`, `func_0601158C`, `D_060118B4[0..9]`).

The sprite checks compare the chips' and stars' texture descriptors, pixels and fog tables
in all six stages. They compare the opening draw commands and palette changes for 16 ticks
per stage and 150 ticks in Forest, covering a full star animation and chip colour cycle.
A separate test starts an attracted chip and star with known random seeds and checks their
positions, offsets, phase and rotation against `func_06042D30` until collection.

It also replays each normal-stage demo in both: the game boots, loads the stage and plays it
with its own frame and all its objects; the port sets the stage up its own way
(`stage_demo_init`) and runs its frame. The player object, its work blocks, the camera object,
GBR's camera block and the two objects' places in the lists match from the start state on
(the first column below). Separately, the player's draw is compared: NiGHTS' morph buffers,
each part `poly_draw_model` draws for the player or the palace's NiGHTS (model and matrix) and
the Gouraud colours they write, with the game's own light fed to the port (second column,
`EXACT_DRAW_TICKS`):

| Demo | Exact ticks | Draw exact | First divergence |
|---|---:|---:|---|
| DEMO00 (Alps) | 3600 | 3600 | (exact to the end) |
| DEMO02 (Snow) | 3600 | 3600 | (exact to the end) |
| DEMO04 (Forest) | 3600 | 3600 | (exact to the end) |
| DEMO06 (Ocean) | 3600 | 3600 | (exact to the end) |
| DEMO08 (Rubber) | 3600 | 3600 | (exact to the end) |
| DEMO10 (Magnet) | 3600 | 3600 | (exact to the end) |

So verified so far: the stage setup, the child standing, walking, jumping and being knocked back
(`func_06022F48` and what it calls), its face animation, the camera following the child
(`func_06030894`), fixed-position cutscene camera mode 1 (`func_060310C4`), per-stage flight
camera height curves (`func_06031298`, `func_06031BA4`), Snow's overhangs (`func_06010348`,
`func_06010BA4`), the Ideya Palace's solid box (`D_0603D910`), roof clamp, and dualization
trigger (`func_0603D9B6`, `func_0603E438`, `func_0603E4D0`, `func_06026880`), Rubber's dynamic
floor (`PRG5P 0x060BF22A..0x060BF5DA` + `terrain_rubber_step`), the full opening cutscene
(`func_060329D6`, `func_06032A70`, Ideya #3 `func_06033598`/`func_060337B8`, Ideya Capture #0
height `func_0603EF88`, Nightmaren #1 `func_060344F0`), and NiGHTS' normal flight (`func_06022774`,
`func_060238E4`, `func_06024172`, `func_060242B0`, `func_06024612`, `func_06023A8A`,
`func_06023C40`, `func_060248A2`, `func_06024826`, `func_06024530`, `func_06024952`,
`func_06023954`, `func_0602AFD4`, `func_06025E7E`, `func_0602641C`), NiGHTS touching the stage
objects on the touch list (`D_060FB7F8`, `func_06016824`, `func_060268F8`: dashing through,
rolling toward, or taking hold), paraloops (the trail manager `func_06017F80` and the paraloop
`func_06018720`, `func_06018910`, `func_06017C90`; not the ribbon it draws), laps through the
Ideya Palace bringing collected items back (`func_0603D9E8`, `func_0603E6C4`), blue chips and
yellow stars (`func_06042880`, `0x06042B70`),
Ideya Capture #0 taking chips (`func_0603F238`, `func_0603F5CC`, `func_0603F714`), solid models
(`func_060176FC`), Ocean's geyser (`PRG4P 0x060B0554`) and launchers (`PRG4P 0x060B0C7C`,
`func_060243A8`), boosters (`0x0604053C`, `func_0602441C`), Snow's hopping snowman while it hops
(`PRG2P 0x060BD0A0`), and Rubber's spring cushion (`PRG5P 0x060BD1E4`/`0x060BD200`), cannon prop
(`PRG5P 0x060BDFA0`/`0x060BDFE8`), and scaled solid platforms (`0x06043E0C`/`func_06043E24`), and
Magnet's body-turn manager (`PRG6P 0x060BC4E4`) and magnet objects (`PRG6P 0x060BBBB0`/`0x060BBBB6`
-> `0x060BBC14`), the Palace end-of-mare transition (`func_0603D9E8 .L0603DE18`, `func_06026728`,
`func_06022152`, `func_0603E638/E66C/E688`, `func_0603E74E`, `func_0603E964`), wind currents
(`0x0603EDA0`/`func_0603EDCC`, `func_0601762C`), Spring Valley's waterfall (`PRG1P 0x060BAC72`,
`0x060BA9F0`, `0x060BAB20`), Forest's swaying poles (`PRG3P 0x060B0DF0`, `0x060B0F10`, and the
grip `0x060B10B8`), holding on to an object (player mode 16, `func_06022988`, `func_06022C16`,
hanging by the hand `func_060289B0`, `func_06028C94`), Magnet's grabber (`PRG6P 0x060B8B4C` ->
`0x060B8BBC`: walking, springing at NiGHTS, carrying him down with his input locked, `0x060B920A`,
and throwing him at the ground; cutting the paraloop trail, `func_06018B1E`; its sprite script
steps, `spr_anim_step`), and NiGHTS hurt (`func_0602543A`, `lbl_0602552A`, the hurt trick
`func_06024D8C`) with the clock that takes 300 ticks off the time (`func_0601B1A4`,
`func_0601B2C4`, `func_0601B280`). The replay omits other stage objects (Nightopians, currents,
course triggers), the other tricks (`D_06024C60`),
special camera curve opcodes (`-2..-6` in `func_06031BA4`), the many effects that draw from the
random numbers (GBR+0x2F0), so an item flying to NiGHTS arrives after a different number of
ticks, and the slave SH-2's and VBlank's drawing, which only the emulator runs.

The draw adds: the player's light, form and body (`func_06028904`, `func_06028CC8`), NiGHTS'
morph buffers (`func_0602AFD4`, `func_0602B0A8`), the NiGHTS waiting in the Ideya Palace
(`player_obj_p2`: spawned by the palace when the child comes within 256 units, `func_0603D9E8`;
set up by `func_060221B0` and `func_06022208`; then turning to watch the child and waking up as
it comes closer, `.L060222A0`, `func_06022390`..`func_06022564`), the light manager
(`func_0604E2B8`) and every light request the demos make (the stage overlay's own preset at
priority 50 and `func_0602CB08`'s preset 8, the opening's 13, the palace's 6 for whoever is within
64 units, the trail manager's dash flash), Nightmaren #0 following the player and aiming
`GBR_LIGHT2_DIR` (`func_060345FA`, `func_06034804`), and the texture picks in
`model_texture_table`: the face animation (`func_0602B226`) and the dash's blinking slots
(`func_0602B168`, whose second-frame loop jumps back into the first's, so only the first slot
blinks; `func_0602B1C6` restores them). Not ported: the special draw `func_06029518`
(`r12+1` bit 1) and Nightmaren #0's movement in its other states.

The DSi draws scaled sprites in list 0 with the player. Spring Valley's scenery advances
its animation script every tick (`func_0603D108`). Splash Garden's scenery keeps the frame
from the placement record (`func_0603D170`). Chips and stars advance their animation on
draw ticks. Attracted items rotate around the player and close in along a cosine curve
on alternate ticks. Their timing depends on the shared random sequence. In live play
an attracted pickup plays its collection sound when it reaches the player.

## Stage objects against the game

`tests/test_objects_port.py` plays all six demos in the game (`tests/object_trace.py`, in
tools/sh2sys) and in the port and compares, on each of the 3600 ticks:

- the points, links, link time, dash gauge, chips, stars, bonus time and chips still needed;
- every object of a ported kind (`HANDLERS` in the test): its place, movement, turn, frame,
  colours and work bytes;
- everything those objects draw: the model or sprite, its frame, the points after morphing
  and the matrix.

Both must match exactly. Points that come from code which isn't ported are fed
to the port as the game gives them, as are the random numbers at the start of each tick.
`tests/test_sfx_port.py` runs on the same harness and compares the sounds: which, when, from which
call, and the pitch and pan set on their channel.

What the demos don't show is driven (`tests/driven.py`): the demo is played in the game and in the
port, at the same tick in both an object standing about is made into the one to test, and the player
is moved into it, as the child or as NiGHTS. Each tick after that the player, the objects, what they
draw (mirrored halves too), the switches' shading and the sounds must be the same.
`tests/test_museum_port.py` has 35 such scenes for Soft Museum, whose demo hardly touches what makes
it special; `tests/test_shared_port.py` has 16 in four dreams for trees, spilled chips, switches and
swinging points.

Things the game does that are easy to miss: a ring's last frame draws with radius scale 0, and
petals of a broken Capture share the pose the Capture was last drawn in. Soft Museum bends one
model at a time: while a spring, gate, wall or platform moves, the wobbling props hold still, and one
whose turn has just come shows the points of the sort before it. A chip that bounces on level ground
has no slope to take a direction from: the divider overflows and `math_atan2` returns the word before
its table, 0x3FFF, so the chip leaves half-way between that and where it was going. Leaves a tree
sheds are turned by where the sine of their roll is in the table, not by the sine.

Where the handlers are:

| File | Objects |
|---|---|
| `rings.c` | rings, star rings, acrobat rings |
| `items.c` | blue chips, yellow stars, their flight to the player, chips a paraloop has to find, chips that spill and bounce |
| `boosters.c` | boosters and the hoops of lights |
| `capture.c`, `palace.c` | the Ideya Capture; the Ideya Palace, the end of a mare and of the dream |
| `solids.c` | placed models, the overlays' props, posts and boxes nothing is drawn for |
| `museum.c` | Soft Museum's: the floor and its ripples, springs, stretch walls, capsules, squeeze gates, the cannon, platforms, wobbling props, flowers, the trick scorer |
| `night.c` | the time running out, the alarm clock and its light, the end of the night |
| `wind.c` | wind currents and their leaves, trees and bushes the child shakes, pinwheels, flurries |
| `objects.c` | sparks, flashes, hidden bonuses, breakable balls, number gates, switches, swinging points |
| `score.c` | points, links and popups |
| `sfx_near.c` | sounds that get louder nearby: eight voices, their loudness and side |
| `fade.c` | fades and flashes: the VDP2's colour offsets, written on logic ticks |

## Live flight

The standard DSi build chooses among Spring Valley, Frozen Bell, Mystic Forest, Splash Garden,
Soft Museum and Stick Canyon. `stage_start_in_flight` uses the palace placement in the stage overlay
and the first capture record from `D_0603EB54`. It skips the opening and enters flight with
7,200 ticks left. `stage_start_live` is the Saturn's own start (the opening, then the child on foot);
the DSi build doesn't use it yet (`docs/progress/child.md`). Returning a freed Ideya starts the next mare, and the
child parts from NiGHTS for a moment (`func_06026728`). The fourth return ends the run.
There is no boss transition: the boss stages (`port/common/boss.c`) run only as demos so far, see
`docs/progress/bosses.md`. Start retries from the first mare after the night is lost or
the dream cleared.

When the time runs out NiGHTS falls and is the child again (`func_0602C534`, `func_060255C8`,
`func_060258A0`), spilling up to 50 chips, and gets the dream's time anew. The alarm clock
(`func_06034CB8`) grows overhead and chases: its light (`func_06035294`) throws the child down once,
and caught in it again the night is over. All of it is in `night.c`; `dream_result` says how the
dream stands, for `run_dream` in `port/dsi/main.c`.

`live_input` translates the platform pad bits into the player layout and saves new presses until
the next 60 Hz tick. `live_tick` uses the same `stage_tick` simulation as recorded play. Live-only
interactions are in `port/common/live.c` and stage models are in `port/common/scenery.c`.
The check build still uses recorded input for the original differential comparisons.

- Each dream has a table of placement handlers, model addresses, collision shapes and
  scale flags. Solid props use the overlay's cylinder and box tests. The placement
  controls whether flying into them causes a bounce. Floating objects move the mesh
  and contact surface together. Stick Canyon's two rail families use separate height
  grids, yaw angles and collision tables.
- Mystic Forest's poles bend at the grip. Splash Garden draws the launchers, geysers
  and pulsing props, and cycles two sets of animated materials. Soft Museum's spring
  cushion reflects one mesh to form the other half and interpolates both halves
  along the selected bounce track: one for the top, where it holds the player for 10 ticks
  and throws them the way it faces, and from below, another for its sides.
- Soft Museum's cannon checks the approach angle using course distance and height.
  It pulls NiGHTS into the mouth, swivels, closes the jaw and holds for 20 ticks
  before firing. The two halves of each squeeze gate share a deformation track.
  The gate releases after 12 ticks with a forward push that decays over 16 ticks.
- A capsule, a platform or the floor puts NiGHTS into a bounce (player mode 8,
  `func_060260C0`): up or down at 8 units a tick (6 from one bounce into the next at a slant), slowing, no
  steering until down to 3.5; the ground, the ceiling or a dash ends it. Platforms take a few hits, then fall.
  In the second and fourth mares the trick scorer (`PRG5P 0x060BED64`) counts while NiGHTS bounces:
  100 points for each trick motion not yet seen, and 10, 20, 30... for each bounce and each
  whole turn.
- The port loads the stage's Gouraud colours and animates the palace, star ring
  and pickup highlights. The DSi uses [brighter palettes](textures.md) to approximate
  additive shading on textured scenery.
- A dash or a grab and release breaks a multipart object into 19 spinning pieces
  and releases eight chips. Mystic Forest's smaller breakables scatter 16 sprites
  and leave a chip that becomes collectible after 16 movement steps. The Forest
  placement flags also select fixed grips, solid obstacles and decorative models.
  Paraloops reveal three winged bonuses that enlarge the loop, attract items or
  refill dash stock.
- Rings, star rings and acrobat rings (`port/common/rings.c`), the Ideya Capture
  (`capture.c`), points, links and their popups (`score.c`) and the flurries of flakes
  (`objects.c`) run the same code in recorded and live play: see
  [Stage objects against the game](#stage-objects-against-the-game). The tricks an acrobat
  ring lets NiGHTS do are still simplified.
- Each dream has three enemy types with multipart sprites from its stage overlay.
  The grabber in Spring Valley, Mystic Forest and Stick Canyon can cut the trail,
  spring forward, catch the player and be shaken off. In the Forest replay its trail
  cut prevents a spurious paraloop at tick 3487.
- All enemies run the game's handlers in demos and live play (`enemies.c`, `dream_enemies.c`):
  they attack, are held, spiral into a paraloop (`0603C4E2`, `0603C594`), or are thrown by a
  dash, bounce and lie stunned (`0603C724`, `0603C79C`, `0603CA88`). They don't meet Nightopians
  yet, and the DSi leaves out some animations for lack of texture memory. Which types there are,
  and what isn't checked against the game: [progress/enemies.md](progress/enemies.md).
- The DSi keeps the counts on the lower screen, in the style of the game's menus
  (`port/common/panel.c`; the dream select's sky, the dreams' names and the lettering come from the
  user's files, `panel_art.c`): only
  links, the acrobat time and the last ten seconds show over the flight.
- The DSi HUD uses the game's numeral, pickup, link, Ideya and gauge textures. Score, bonus
  timing, trails, absorption particles and explosions are approximations. The original text
  layers and the full set of stage-specific effects remain open.

`tests/test_game_port.py` additionally runs five input sequences per stage with no demo buffer.
It checks input edges, pause, movement, timeout, ring collection, combat, the display-list budget
and texture coverage by address and size. It compares each stage's Gouraud tables with
`060114EC` and checks 64 ticks of animated colours against `0603D48E`. It tests cylinder
and box impacts, both rail grids, moving meshes, breakable objects, cannon and gate
timing and hidden bonuses. It checks a model and its materials from each dream, counts
all 16 sprites in each tested hoop and compares ten palace, Capture, cannon and gate
poses vertex by vertex with the SH-2 draw routines. Nine controlled encounters check the attacks and an interrupted grab
in each relevant stage. Four spiral trajectories are compared against the SH-2 routines
for a total of 256 ticks. A separate test places the player at each capture with 20 chips and
checks the absorption timer and all four palace returns per stage. The Saturn replay comparisons
run separately.

## The front end

`port/common/title.c` is game mode 3. The city and the logo are one 704x224 scroll screen (NBG1); its clear
dots, inside the logo's letters, show the falling sparks (VDP1) and the back screen's sky. Each tick makes one
spark; NiGHTS blinks every 32 to 287 ticks; the words toggle every 64. A demo starts after 900 ticks. Start
counts only once the picture has faded in, and the dream select loads 49 ticks later. `tests/front_sys.py` runs
the game's own main loop with a pad to press, and `tests/test_front_port.py` compares every picture: 724
pictures and 97,145 sprites are the same, with the map, colours, registers and fade. Left out: the dream
select's sphere, which the game already draws during the fade, one dot wide and behind the picture.
