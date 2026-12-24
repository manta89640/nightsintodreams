# The child on foot, the time running out, the lost night

Branch `claude/port-walk`. How far it is, what was found out, and what to do next.

## What works

- **The real start** (`stage_start_live`, `stage.c`): the dream's opening, the child walking with the
  pad, entering the palace and becoming NiGHTS. The DSi starts every dream so (`DREAM_FROM_START` in
  `port/dsi/view.h`); its checks still start in flight (`DREAM_IN_FLIGHT`). The time isn't shown while the
  player is the child, and the lower screen says where to go.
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
  and compares each tick's player, camera, time, random number, objects, drawing and sounds. All
  scenes are exact: "into the palace" and the fall in all six dreams (1,620 to 1,900 ticks), and in Spring Valley
  "the night is lost" (2,500 more: time up, fall, thrown down, caught), "back to the palace" (NiGHTS again, the
  clock shrinking) and the Capture on foot and while falling. Recording them all takes about 7 minutes, run side
  by side by name; then they are in `build/test_cache`. Sounds that get louder nearby are compared too.
- The existing tests pass (game, objects, shared, museum, sfx, sky, terrain, model). The child's footsteps are
  compared in all six demos by `test_sfx_port.py`.
- `test_game_port.py` plays all six dreams in the port alone for 7,400 ticks with five pads: each sprite drawn
  has its texture uploaded, nothing goes over the list, and with no input NiGHTS falls at 7,200.

Writing a scene: steps in `tests/played.py` (`pad`, `to`, `time_left`, `chips`, `place`);
`to(tick, x, z)` steers the child to a place. In Spring Valley the palace is entered with
`to(130, 4095, 2880)`, at about tick 1,150.

## Not checked, or not done

- On the DSi (melonDS) the opening, walk and palace were looked at in all six dreams: nothing missing, at most
  5 of 961 pictures late. In live flight about 45 of 8,500 pictures are late, the same as before, and it moves by
  ten either way with when the buttons are pressed: compare several runs. Not tried on a real DSi.
- `child_scalded` (`0x06025C4E`, ground that hurts) was written from the code and never compared.
- The clock being knocked away by contact has no scene, nor have the Capture's special cases in the last mares of
  Mystic Forest (`0x0603F3DC`) and Stick Canyon (`0x0603F27E`).
- Flying enemies' effect on the child wasn't looked at.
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

## What the switches work

Splash Garden's bursting flower (PRG4P `0x060BD574`) and Mystic Forest's lid (PRG3P `0x060BDAAC`) are in
`port/common/switched.c`, and exact in `test_shared_port.py` ("flowers", "lid") and the demos.

## Next, in order

1. A results screen that reads `dream_result`.
2. Frozen Bell's sleigh (PRG2P `0x060B0E04`) and its sound, which `tests/played.py` leaves out.
3. Flying enemies and the child; the music when time is short.
