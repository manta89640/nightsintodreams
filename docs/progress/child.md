# The child on foot, the time running out, the lost night

Branch `claude/port-walk`. How far it is, what was found out, and what to do next.

## What works

- **The real start** (`stage_start_live`, `stage.c`): the dream's opening, the child walking with the
  pad, entering the palace and becoming NiGHTS.
- **The time running out** (`night_step` in `night.c`): NiGHTS falls (`player_fall_start`,
  `player_fall_step` in `player.c`), spills up to 50 chips (`item_spill_all` in `items.c`), is the child
  again and gets the dream's 59,940 ticks. The camera comes in, and the other player object stays behind.
- **The alarm clock**: it waits overhead, grows, follows, chases, is knocked away, and its light throws
  the child down, then catches it. Then the picture whitens and 130 ticks later `sp->night.over` is
  set (in live play also `LIVE_NIGHT_OVER`).
- **The ground under the child** (`child_surface`): footsteps' sounds, deep ground, ground that hurts.
- **The result**: `dream_result(sp, &out)` (`live.h`) gives going / night over / clear, the mares done,
  the points of each mare and the total. Nothing reads it yet.

## How it was checked

- `python3 tests/test_walk_port.py [part of a scene's name] [-v]` plays the Saturn game with a scripted pad
  and compares each tick's player, camera, time, random number, objects, drawing and sounds. Both
  Spring Valley scenes are exact: "into the palace" (1,200 ticks) and "the night is lost" (2,500 more:
  time up, fall, thrown down, caught). Recording takes about 5 minutes, then it is in `build/test_cache`.
- The existing tests pass (game, objects, shared, museum, sfx, sky, terrain, model). The child's footsteps are
  compared in all six demos by `test_sfx_port.py`.
- `test_game_port.py` plays all six dreams in the port alone for 7,400 ticks with five pads: each sprite drawn
  has its texture uploaded, nothing goes over the list, and with no input NiGHTS falls at 7,200.

Writing a scene: steps in `tests/played.py` (`pad`, `to`, `time_left`, `chips`, `place`);
`to(tick, x, z)` steers the child to a place. In Spring Valley the palace is entered with
`to(130, 4095, 2880)`, at about tick 1,150.

## Not checked, or not done

- **The DSi still starts in flight** (`restart_stage` in `port/dsi/landview.c` calls
  `stage_start_in_flight`). For the real start change that call, then see to: `live_check` and the pace
  run in `port/dsi/main.c`, which expect flight; the time, which the Saturn hides while the player is
  the child (`0x0601B3C4`); and the camera and pad on foot, which nobody has tried on the DSi.
- **Live flight got slower on the DSi, cause not found.** The check ROM's `Live@0` run (Mystic Forest, 2 s)
  has 9 of 68 pictures late and 9% idle; the commit before (`89731bf`) has 0 of 64 and 16%. The recorded
  runs didn't change. The simulation is the same tick for tick (300 ticks compared: position, motion, points,
  sounds). Leaving out the clock's object didn't help (11 of 65), nor did leaving out its textures
  (10 of 66). Music takes longer too (1,711 ms against 1,236), so the next thing to try is
  whether the added code only moves the hot loops in the instruction cache.
- Only Spring Valley was compared with the Saturn. The other dreams' openings, walks and falls weren't.
- `child_scalded` (`0x06025C4E`, ground that hurts) was written from the code and never compared.
- The child walking back to the palace after a fall, the clock shrinking then, doing the mare on foot, and
  the clock being knocked away by contact have no scene. On foot the Capture must not take chips while the
  player's handler is `0x060255C8` or `0x060258A0`: `capture.c` (`0x0603F450`, `0x0603F402`) lacks that test.
- Flying enemies' effect on the child wasn't looked at.
- `night_fade_handler` writes `sp->colour_offset`; the picture work may have its own way of doing this.
- The clock's ringing gets louder nearby: `snd_play_positional`, song 7, 1, 56. Not ported.
- The music changing when little time is left (`func_0602F644`, `func_0602F684`): not ported.
- `func_060255C8`'s special cases (morph 5, trick 3, the flag at GBR+39), and its uses by Frozen Bell's
  sleigh and Stick Canyon's vehicle (PRG2P, PRG6P): not ported.
- `meshed` draws the thrown child with the mesh bit; what the DSi shows for it wasn't looked at.
- Live flight's own stand-ins for unported things reuse the game's sprite handler, so
  `test_walk_port.py` doesn't compare "sprite".

## Found out about the original

| Address | What it is |
|---|---|
| `0x0602C534` | each tick: falls below 0x7C000000 or no time left as the child: lost; no time left as NiGHTS: the fall |
| `0x060255C8`, `0x060258A0` | the player's handlers while NiGHTS becomes the child and falls |
| `0x06034C4C`, `0x06034CB8` | the alarm clock: set up, each tick |
| `0x06035280`, `0x06035294` | its light. `0x0603547A` throws down or catches; `0x06035574` holds the caught child |
| `0x060354F8` | the child thrown down |
| `0x06043A34`, `0x06043A58` | the spark of a hit |
| `0x0603E500` | the camera coming in; `0x06033054`, `0x06033142` the fade to white |
| `0x06024C60` | the trick moves' table; 5 (`0x06024E04`) turns the child's mesh bits over (`0x060294D4`) for 180 ticks |
| `0x060259D4` | per dream, each ground's class; `0x06025A4C` the nine classes' code |
| `0x06025C44` | where in the walk a foot was last heard |
| `0x060DB2E8` | set to 31 when the ground hurts the child; read in `0x0600EE48`'s file and `0x0602F104`'s, not followed |

- The clock's first state returns from the whole handler: it is neither kept off the ground nor drawn.
- The light's top is divided by 1 as a negative number. When the clock is lower than the light's foot
  the division overflows and the top is 0x80000000: the port does the same.
- PCOMH's data (0x0608xxxx, 0x0609xxxx) is reached with `gmem_at`, not `stage_mem`.

## The switches in Mystic Forest and Splash Garden (read, not written)

Put them in a new file, run always (not only live), in place of `garden_pulse_handler` in `stage.c` and
the lid in `scenery.c`. `+n` is a byte of the object's body, `w` a 16-bit field.

**PRG4P `0x060BD574`, a flower** that bursts when its switch is pressed.
- Set up: +0 = w(+2) >> 5 (which switch), state 0, w phase(+6) = random, pose(+44) = 0; then `0x060BD5AC`.
- Draw ticks: translate, rot y, rot z, scale (+32, +36, +32), model `0x0609C9E0` as `poly_draw_model_color`, its points
  the shared buffer `0x060F54F8`. Other ticks: +32 = 0x30000 + 2 sin(phase) x 0x18000, +36 = 0x30000 less the same.
- State 0: switch off: phase += 0x400. On: step(+8) = +-0x0CCC towards 0x4000, count(+4) = 5, state 4.
- State 4: phase steps to 0x4000; after 5: count 5, state 8.
- State 8: draw ticks count down to the burst; others add the rate for the pose (table `0x060BD850`, pairs of points
  and rate) up to 0x20000, phase += 0x1000, and morph the points (`func_06041D08`, `stage_morph_points`).
- State 12: phase += 0xA00, pose on; at 0x20000 back to state 0 and pose 0.
- The burst: sound 3, 3, 8; `0x060BD55C[switch]` counts them: 6 chips, then 5 stars, 4 stars, then 1 star each time
  (`func_060429E0`); state 12.

**PRG3P `0x060BDAAC`, a hanging lid** moved by switch 0 (`0x06043AB8`).
- Fields: w count +0, w tilts +4 and +6, w spin +8, glow +10, saved course +11, w phases +12 and +14, height +16,
  boxes +20, saved player course +32 and y +36, speed +40, state +60. Each tick is `0x060BDB00`.
- Set up: switch on: boxes `0x060BDDBC`, state 8, height 0xFEE80000. Off: boxes `0x060BDE0C`, state 0, height 0xFFC40000.
- It collides as a solid (radius 0x10000). NiGHTS touching it is turned back and put at the saved course and y.
- Draw ticks: `0x060A1F38` coloured; then at the height, turned by +4 (x), +8 (y), +6 (z), `0x060A1A68`. Other ticks: the
  state, spin += 0x400 unless 0 or 0x8000, and every fourth tick glow += 2: 200 words blended from `0x060A1F6C` and
  `0x060A20FC` (`func_06043EF4`, like `switch_shade` in `objects.c`).
- State 0: switch on (4): A. State 4: off: B; else speed -= 0x8000, up to 0xFEE80000, then state 8.
  State 8: off: B; else it sways: phases += 0x100 and 0x600, tilts sin and cos of +14 x 0xF00.
  State 12: on: A; else speed += 0x8000, down to 0xFFC40000, then state 0.
- A: spin += 0x401, speed 0, boxes `0x060BDDBC`, state 4. B: spin &= ~1, speed 0, boxes `0x060BDE0C`, state 12.

## Next, in order

1. The slower live flight: find what costs the time (see "not done").
2. The real start on the DSi (first item of "not done"), with pictures looked at in all six dreams.
3. Scenes for the child getting back to the palace, the clock shrinking and the Capture on foot; fix `capture.c`.
4. The openings and falls of the other five dreams in `test_walk_port.py`.
5. The two switches, with scenes.
6. A results screen that reads `dream_result`.
7. Flying enemies and the child; the clock's ringing; the music when time is short.
