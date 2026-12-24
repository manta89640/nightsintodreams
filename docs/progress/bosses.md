# The boss stages: state of the port

Odd stage numbers are the bosses: 1, 3, 5, 7, 9, 11 (and 13/15, the last boss). Each has an
attract demo, `DEMO01` to `DEMO11`, that is an exact reference.

## What works

**Stage 1 (Gillwing) is exact over its whole demo**, 1,800 ticks from the loaded state:
NiGHTS, camera, clock, links, lights, the boss's body, its animation, its 22 segments' places,
which are left, the pieces that fall off, the cave's plants and placed models, 52,341 model
draws with their matrices and points, and 88 sounds. The demo has three thrown heads (ticks
620, 1205, 1705) and a paraloop cut (917).

    python3 tests/test_boss_port.py        # also in make test

Left out of that comparison: the camera's yaw for the start and tick 0 (1/65536 of a turn off),
the boss's `work0` and `gfx` (kept in `struct gillwing`; its fields are compared one by one), the
picture's fade from tick 1674 (the demo's end, not the stage's), and four parts of VDP1 VRAM
that the loading draws to (`NOT_PORTED` in the test). VRAM is compared at the start only, so
**the boss's Gouraud colours and its flashing palettes are not checked in play**.

**Written from the code, never run against the game**, as the demo doesn't get there: the bite
in a dive, the boss's death (`dying`, `last_piece_handler`), time running out, stunned hits.

| File | Holds |
| --- | --- |
| `port/common/boss.h`, `boss_internal.h` | the stage's interface; what the bosses share |
| `port/common/boss.c` | view, course, camera, clock, fades, jointed animation, paraloop test, lit models, positional sounds, start |
| `port/common/boss_valley.c` | Gillwing and its cave |
| `tests/boss_trace.py` | records a boss stage in the game: demo, or other input (`pads`), memory changes (`steps`), a longer demo (`timer`) |
| `tests/test_boss_port.py` | the comparison |
| `tools/overlay_dis.py`, `tools/boss_watch.py` | condensed disassembly; which handlers and code a demo runs |

Hooks: `boss_stage(stage)` in `stage_init` (stage.c), `boss_bind` in `stage_spawn_bind`,
`boss_cam_height`/`boss_cam_yaw` in camera.c, the flat floor in ground.c, `prg_overlay_base` in
player.h. A normal stage takes none of them.

## Not done

- **It can't be played.** `stage_start_live` refuses odd stages, and no platform code loads a boss's
  files. Only `stage_demo_init` with `stage_files` as in `tests/test_boss_port.py:files()` works.
  Nothing has been drawn on the DSi; the code only compiles there.
- What a boss leaves behind: `boss_spawn_remains` is a stub (0x06033D44, below).
- Winning and losing end in `sp->boss.outcome`, which nothing reads. The results are not ported.
- The sky (0x060C3E98, clouds 0x060C4118, VDP2) only asks for its lights.
- Positional sounds start but have no volume: `near_voice.volume` holds the game's, and `sfx.h` has
  no way to pass it on. Nor is the pan done. `boss_music` only notes the CD track.
- Stages 3 to 15.

## Next steps, in order

1. Scripted runs with `boss_trace.record(1, pad=..., steps=...)`: the bite, health poked to 2
   and then a head thrown, a cut that kills, the time poked to a few ticks. Compare as the demo is.
2. Compare the shading and palettes in play: record `vram`'s two CRCs without the parts in `NOT_PORTED`.
3. `boss_spawn_remains`, then the results.
4. The DSi: load the files, enter after the fourth mare, look at boot-check shots. Watch texture memory
   (256 KB) and polygons (2,048). A flash changes seven palettes a tick (`TEX_CHANGES` is now 16).
5. Stage 3, then 5, 7, 9, 11: a `struct boss_type` in a file of its own, a row in `type_of()`,
   `BOSSES` and `STAGES` in the test, `OVERLAY_RAM` in boss_trace.py.

## How a boss stage loads (0x0602E51E, 0x0602E6E4)

Files, for boss n = stage / 2 + 1, where they stay during play:

| File | Address |
| --- | --- |
| `PRGnM` | 0x060C0000 |
| `MCOMH` | 0x06080000 |
| `RDnMH` | 0x06086000 |
| `RDnM` | 0x00200000 (`RD4M`: 0x00210000); the animations are in it |
| `MCOM` | 0x0029F000 |

As a normal stage, but: the score starts as the sum of the four mares; the time is 7,200 ticks;
no chip or material animation; the floor is 0x04000000 everywhere (0x0601040C) except on stage 7,
which has a landscape. **Heights grow downward.** Courses are in 0NIGHTS: `D_06018ECC[stage]`.
The program's init puts NiGHTS at course position 0x10000000, which wraps to 0x03720000 on
stage 1, at height 0x01000000.

| Stage | Far clip | Fog near, scale | Fog colour | Types | Placements | Model textures |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | 0x06000000 | 1024, 1024 | 0 | 060C52B8 | 060C54D4 | 060C571C |
| 3 | 0x05000000 | 770, 1024 | 0 | 060C2940 | 060C2CF4 | 060C2FF0 |
| 5 | 0x07FF0000 | 9999 | - | 060C3C40 | 060C3C4C | 060C3C50 |
| 7 | 0x10000000 | 9999 | target 0x5EF7 | 060C4BCC | 060C4C38 | 060C4CD0 |
| 9 | 0x0A000000 | 1536, 512 | 0 | 060C2F78 | 060C3054 | 060C30E0 |
| 11 | 0x06000000 | 256, 512 | b 0x2000 | 060C4010 | 060C402C | 060C2790 |
| 13, 15 | not looked at | | | 060C8D5C | | |

The spawn window is 1,024 units (1,536 on stage 3). Stage 9 starts on player course 2. CD tracks
by stage (D_0602B760): 5 has 10, 9 has 13, 11 has 14; Gillwing asks for 8 at its first dive.

The camera for all six stages is written in boss.c, but only stage 1's is checked. The
cam_target_obj it keeps in view is the boss; on stage 7 it is NiGHTS, on stage 5 D_0602FF4C.

## Shared code in the game

| Address | What |
| --- | --- |
| 0601984E | jointed animation, record at 060FE72C; `joint_anim_step` describes it |
| 060324F8, 06032C18, 06032C3C, 06032C5C, 06032C98 | the fight's clock; time up: 130 ticks, then game mode 6 |
| 06033142 | a fade; started by 06032F74 (in), 06033054 (time up), 060330B4 (defeated) |
| 0600E968, 0600EA20, 0600E8D0 | positional sound: start, distance to volume, the voices' ticks |
| 0601F35E | is a sphere in the picture |
| 06041C4C | bends a model between poses |
| 0601BC58 | results after a win |
| 06033D44, 06033D5C | what a boss leaves: model 06085298 bent between 06084A34, 06084CC8, 06084F5C (06034210), turning (+64 y, +80 z, +16 x a tick), scale 2, ramp 060342CA, sinking to 128 above the ground. When GBR+33 is 1: state 2, sound (4,1,51), spawns 06033EFE (06033F40, 060340C4: the second model 060852B0 that follows it) |

**After a win**: 0601BC58 waits 90 ticks, moving the fog 8 units a tick nearer, down to 384. Then
GBR+51 = -1, pause lock, score and tone set-up (0603B84C, 0603BA0C: not read), CD pause, sound
(2,3,0), fog scale 0x800, and 7 in the player's body +60. A schedule at D_0601BDFC follows (tick, function): 60
0601BECC, 120 0601BEE0, 150 0601BEF0, 160 0601BEB8, 180 0601BF00, 210 0601BF14, 240 0601BE5A,
380 0601BE68, 410 0601BE88, 540 0601BE50. The score multiplier is somewhere in 0601BE9C to
0601C350; it has not been read.

## Gillwing (PRG1M)

| Address | What |
| --- | --- |
| 060C42B8 | the program's init |
| 060C022C, 060C0334 | the boss: init, flying |
| 060C0500, 060C0790 | stunned by a thrown head, by a paraloop |
| 060C0878, 060C0934 | a new head growing; dying |
| 060C2E18, 060C2F64, 060C30B0, 060C30F8 | falling head, segment, last piece |
| 060C0B1C, 060C0C60, 060C19DE, 060C3B98 | animate, collide, draw, flash |
| 060C3E1C, 060C3E98, 060C4118 | sky, its scrolling, clouds |
| 060C45A0 to 060C4E38, 060C4F24, 060C4FA8 | plants, turning models |

Health is 21: a thrown head costs 2, a cut one for each segment. Links are 2 for a head, and for a cut the
number of segments; a tick without either sets them to -1.

Oddities that had to be kept: after a bounce with a sound the vertical speed becomes the sound's wait
counter, a register reused (`fall`); the last piece's pull toward the middle uses a product's high word
twice (`drawn_in`); `math_atan2(0, 0)` reads the word before its table, 0x3FFF, which decides the
dive at tick 1168. That read is at 0x1600A602, outside the emulator's memory map; boss_trace.py masks
the address, and stages that load without that mask fail (stage 9).

## The other bosses' handlers

As run by the demos, with (first tick-last tick, times run) where not all the time. Their roles were not
worked out: only the handlers are known.

- **3 (PRG2M)** manager list: 060C22D0, 060C01B6, 060C1054 (7 of them), 060C1ABC, 060C029C (68-1784, 39),
  060C03FC (245-1610, 246). Stage list: 060C21CC (11), 060C16A0 (2), 060C162C, 060C1230 (0-304),
  060C1734, 060C1978, 060C190C, 060C129C (0-633), 060C157C (305-725), 060C1EC6, 060C1F24, 060C1EF4,
  060C1F0C, 060C12DC (634). Effect list: 060C177C (0-1166), 060C14B4, 060C186C (1167-1279).
- **5 (PRG3M)** manager: 060C385C, 060C18A8 (12 at tick 0), 060C1944, 060C31D4, 060C19E0 (46-1709),
  060C1ACA (1710-1768), 060C1C12 (1769-). Effect: 060C0164, 060C361C, 060C36B0, 060C37C4, 060C02B8,
  060C038E, 060C32F8, 060C3544, 060C0430, 060C0532 (1482-1520), 060C3390 (1710-).
- **7 (PRG4M)** manager: 060C3714, 060C1FCE, 060C2C3C (0-394), 060C258E (539-1683), 060C2754
  (1684-1752), 060C2804 (1753-), with 06033D5C from 1753, so this demo seems to defeat the boss. Stage: 060C49F6,
  060C4A24, 060C4B0C. Effect: 060C3EE0. NiGHTS is hurt three times (0602543A).
- **9 (PRG5M)** manager: 060C2412, 060C0108 (0-1), 060C2784, 060C018C (2-). Stage: 060C23CC (6), 060C1E6C, 060C1F78,
  060C1F38. Effect: 060C21E8, 060C2284, 060C2344, 060C2158, 060C1650 (75-), 060C1B10, 060C1B9C, 060C19D0.
- **11 (PRG6M)** manager: 060C250E, 060C021C, 060C12B0, 060C1080, 060C0218. Stage: 060C1A7C (5),
  060C2074, 060C1350 (15), 060C1D74 (621-866), 060C1920, 060C1E54, 060C1EF4. Effect: 060C22CC, 060C2210.
