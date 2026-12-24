# Enemies and Nightopians: where the port stands

Branch `claude/port-enemies`, stopped on 2026-12-24 before it was finished. Addresses in the
enemy overlays are given as the low half: `0xB71C` in PRG3P is `0x060BB71C`.

## What works

All 18 enemies of the six normal dreams run the game's own handlers, in the demos and in live
flight alike. The old patrols and the approximate tumble in `live.c` are gone.

| File | What is in it |
|---|---|
| `port/common/enemies.h` | the types, the kinds and the helpers they share |
| `port/common/enemies.c` | caught, thrown and stunned; swooper, striker, chaser, grabber; textures |
| `port/common/dream_enemies.c` | the six that only one dream has, with what they throw |
| `port/common/alife.c`, `alife.h` | the A-Life records: read from `AL*P.BIN`, handed out, freed |

The hooks are `enemy_bind` in `stage_spawn_bind` (stage.c), `alife_init` in `stage_init` and
`enemy_textures` in `live_textures` (live.c).

### Checked against the game

- `tests/test_objects_port.py` compares every enemy, what it throws and all their draws on each
  of the 3600 ticks of the six demos: exact, apart from `LATER` below. `ENEMIES` in that file has
  the handlers. Seen in the demos: hoverer and spores, snowman, a chaser and a thrown enemy
  (dream 2), lit one with its lights, grabber, a striker caught in a paraloop (dream 4), juggler
  and balls, lurer, dangler with its sparks, chaser and grabber attacks (dream 10).
- `tests/test_sfx_port.py`: all sounds from the enemies' code, exact in the demos.
- `LATER = {(0, swooper), (6, swooper), (10, chaser)}` differ and are skipped. The swoopers hunt
  Nightopians from tick 3569 (dream 0) and 3533 (dream 6). The chaser aims by the number of its
  object (`0x060D0010 + 96 * index`, see `chaser_pursue`), which is 24 lower in the port, probably
  because the Nightopians' objects are missing. Remove `LATER` once they are ported.
- `tests/test_game_port.py --part live`: 30 live flights, and in range a grabber, striker and
  chaser each attack; all textures they need are uploaded.

### Not checked against the game

Ported from the code, but no demo shows it and no driven scene was written:

- being stunned after a throw, and bouncing off a ceiling (dream 2's throw covers the ground);
- the swooper's spit; the snowball that hits, the block of snow and its pieces; the bolt of the
  lit one; the juggler's ball hitting and being paralooped; the lurer from `LURE_PASSES` on; the
  dangler's shock; the hoverer swelling up, pushing and being dashed into;
- everything with Nightopians (hunting, eating): nothing triggers it yet, because no record gets
  its `contact` bits.

## Half done or missing

- **Nightopians**: only the records are there (`struct alife`). No behaviour, drawing, eggs,
  Mepians or star counter. See below for what is known.
- **Nightmaren out of the palace** (`func_060344F0`): only what was there before.
- `func_06043F5A`, the three sparks as the grabber throws the player down: `grab_carry` only draws
  their random numbers.
- The dangler while NiGHTS is a magnet (`D_060446C8` is 1): `0xDB08` in PRG6P.
- The swooper's spit should cycle its colours: a CLUT copy from tables at `0xC4B0` and `0xC654`
  in PRG2P, eight palettes. The port shows one.
- The record of a grabber that has thrown the player is never freed; neither is the game's.

## DSi texture memory

The full enemy animations don't fit into the 256 KB: they were over by 3 to 12 KB in dreams 0,
4, 6 and 8. `stage_play.plain_enemies`, which the DSi sets, draws the first animation instead of
those in `enemy_type.plain` (in dream 8 that includes the
striker's swing, the chaser's spin and being thrown or stunned); frames for hunting and eating (`enemy_kind.with_prey`) aren't loaded
at all. The states and hits aren't affected. On 2026-12-24
`dsi-check` passed with nothing left out in any dream, 29 pictures a second in the recordings and 27
to 29 in live flight (Mystic Forest, two runs). **There is almost no texture memory left: since the alarm clock came
in, the six dreams take 150 to 169 of 176 KB. They fit thanks to a tighter packing (`port/common/pack.c`), and
`test_game_port.py` fails if a dream no longer does.** The Nightopians' sprites won't fit without a different scheme, such as
loading by mare or packing at lower resolution.

## What was found out about the original

### Types

Every enemy starts at its init handler, which the placement list names. "Tick" and "caught" are
relative to it (`enemy_kinds`; dream 2's swooper has `0x16` more). "Species" goes into the record.

| Dream | Type | Init | Sprites | Scripts | Species | Colour when thrown |
|---|---|---|---|---|---|---|
| 0 PRG1P | hoverer | `9C60` | `70AC` | `9C3C` | 3 | `1B02` |
| | swooper | `8A8E` | `4A68` | `8A50` | 1 | `1B01` |
| | grabber | `9390` | `62D4` | `95C0` | 2 | `1B00` |
| 2 PRG2P | snowman | `D020` | `8510` | `D2B0` | 3 | `1B02` |
| | swooper | `BE40` | `44E0` | `BE18` | 1 | `1B01` |
| | chaser | `C7AE` | `610C` | `C780` | 2 | `1B00` |
| 4 PRG3P | lit one | `C664` | `A04C` | `D190` | 3 | `1B02` |
| | striker | `B71C` | `5F7C` | `B6FC` | 1 | `1B00` |
| | grabber | `BDDC` | `8F38` | `C00C` | 2 | `1B01` |
| 6 PRG4P | striker | `C5A4` | `6E04` | `C584` | 2 | `1B00` |
| | swooper | `BC5E` | `5418` | `BC20` | 1 | `1B01` |
| | juggler | `CCA8` | `A0C0` | `CC84` | 3 | `1B02` |
| 8 PRG5P | striker | `B540` | `4718` | `B520` | 0 | `1B00` |
| | chaser | `BC56` | `7A94` | `BC28` | 2 | `1B01` |
| | lurer | `C542` | `9CC4` | `C4F4` | 3 | `1B02` |
| 10 PRG6P | grabber | `8B4C` | `4738` | `8D7C` | 1 | `1B00` |
| | chaser | `942E` | `5AF8` | `9400` | 2 | `1B01` |
| | dangler | `9CC4` | `7CA4` | `9CB0` | 3 | `1B02` |

Placed: dream 0: 8 hoverers, 7 swoopers, 2 grabbers; 2: 2 snowmen, 4 swoopers, 2 chasers;
4: 7 lit ones, 5 strikers, 3 grabbers; 6: 3 strikers, 3 swoopers, 4 jugglers; 8: 4 strikers,
1 chaser, 3 lurers; 10: 2 grabbers, 1 chaser, 7 danglers.

Shared code in 0NIGHTS: caught `0x0603C4C4` (start) and `0x0603C594` (64 ticks, then 200 points),
thrown `0x0603C724` and `0x0603C79C`, ground and ceiling `0x0603C9F4`, stunned `0x0603CA88`, a new
record `0x0603CE70`.

Oddities the port keeps: the lit one only hunts to the left (it tests the wrong bit); the lurer
adds its course speed to its height while hunting; an enemy whose window has passed isn't freed.

### Nightopians (all in 0NIGHTS; read, not ported)

- Files `AL1P` to `AL6P` are loaded at `0x06080000`, before `PCOMH` takes that place. They begin
  with 32-byte records ended by -1 (23, 23, 22, 10, 10 and 14 of them); `alife_read` has the
  layout. The rest is graphics.
- Records: 127 of 128 bytes at `0x060CC000`. Lists in use and spare `D_060CFFC4`, `D_060CFFC8`;
  counts by sort `D_060CFFCC`; hurt `D_060CFFA2`; own random numbers `D_06035A6C` (`alife_random`).
- `0x06035A74` runs them. Every eighth tick it gives those within 1024 units an object
  (`0x06036044`); `0x06035B5C` and `0x06035BA0` do those far away; `0x06035CB8` tests the pairs and
  sets `contact`, touching within 16 units, seeing within `senses` * 16. Read this again when
  porting: on which ticks the bits are cleared wasn't settled.
- Movement `0x06035E28`; ends of courses `0x06035EBC` (table `0x060397B6`).
- By stage of life: egg `0x06036140`, fixed `0x0603625C`, normal `0x060362EC`, choosing what to do
  `0x060364E8`, dying `0x0603689C`, breeding `0x0603697C` (looks mixed at `0x06036C08`),
  caught `0x06037278`, egg touched `0x06037360`, hatching `0x060373E4`.
- State table `0x060395B0`, states 0 to 82 with code from `0x0603742E` to `0x060389D4`; scripts
  `0x060398BA` and `0x06039A2E`.
- Drawing `0x06036CF6`: five sets of parts, tables `0x06039360`, `0x06039584`, `0x060672F0`. It puts
  commands straight into the VDP1 list, so `tests/object_trace.py` doesn't see them: a test needs a
  recorder of its own that hooks `vdp1_zsort_insert`.
- Placed ones: types 16 and 17 `0x0603B5F4`. The star counter by the palace: type 22, `0x0603BA6C`,
  10 points a star within 32 units, sound (3,1,26), sprite `0x06014D12`.
- Sounds: (3,1,26) at `0x06037DC2`, (3,1,42) at `0x06037DF0`; also (3,1,46), (3,1,41) and (3,1,44)
  when hit, (3,1,18) and (3,1,19).
- Saving: `0x0603B84C` and `0x0603BA0C` copy the records between dreams, to `0x002FC000` + stage *
  1024 and `0x002FF000` + stage * 8. The loader at `0x06035688` takes that copy instead of
  the file if it is there. Keeping it between sessions needs those two blocks on the card.
- `0x06034C4C` to `0x06035588` is the alarm egg, which belongs to the mare loop.

### Nightmaren

`0x0603444C` to `0x06034A3C`: five objects with handler `0x060344F0`, 13 states in the table
`0x0603456C`, sprite `0x06014B6A` with script `0x06014CCA`, colours blended by `0x06034A3C` from the
tables at `0x06034B0C`.

## Next steps, in order

1. Driven scenes (`tests/driven.py`, `put` an enemy near the player) for what isn't checked above:
   spit, snow, bolt, balls, lure, shock, swelling, stun.
2. Nightopians: the manager and `contact` first; `LATER` should then go. Then states, then drawing,
   with a recorder for the VDP1 commands.
3. A plan for the DSi's texture memory before any Nightopian is drawn there.
4. Eggs, Mepians and the star counter; then the Nightmaren's other states.
5. The spit's colours, the grabber's sparks, saving between sessions.
