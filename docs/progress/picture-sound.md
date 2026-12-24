# Picture and sound of the normal dreams: where it stands

Branch `claude/port-picture`, 24 December 2026.

## Works

| Piece | Files | Checked |
|---|---|---|
| Fades and flashes (the VDP2's colour offsets): opening, cuts, whitening at the palace, dualizing flash, end of a demo | `port/common/fade.c`, `port/dsi/tint.c`, `sky_dim` in `port/dsi/sky.c` | The offsets and the layer select equal the game's on every tick of the six demos (3,600 ticks each, `tests/test_objects_port.py`). On the DSi only the opening's shot was looked at |
| The sound driver's volume and fade (command 5), level offset (0x18), places of the effect program's inputs 1-4 (0x11) | `snd_volume`, `snd_level`, `snd_input_pans` in `port/common/snd.c` | Against the real driver, 20 s of each of the six stages with effects and `snd_render.mix_script`: all notes paired, no lasting register difference, 0 samples of the effect program different (`tests/test_snd.py`) |
| The same in the fast renderer | `find_pan_gains`, `pan_inputs` in `port/common/snd_fast.c` | `tests/test_snd_fast.py`, "with volumes": the mix's level within 0.03 dB at the median |

`tests/test_snd.py` needs `build/snd_ref/snd_ref` built again (`sh tools/build_snd_ref.sh`):
it logs the effect program's coefficients now. With an older one the "replay ... with
volumes" lines fail.

Late pictures in 40 s of live flight in each of the six dreams (`make dsi LIVE_SOAK=1`, then
`tools/dsi_run.py build/dsi/live/nights.nds`), late / pictures, and idle time:

| | FORE | ALPS | MAG | SEA | RUBB | SNOW |
|---|---|---|---|---|---|---|
| Before | 8/1318, 20% | 3/1312, 16% | 3/1453, 22% | 6/1295, 25% | 13/1587, 13% | 2/1404, 22% |
| With the fades | 6/1331, 20% | 4/1315, 16% | 6/1464, 21% | 14/1290, 25% | 0/1470, 16% | 2/1445, 21% |
| With the nearby sounds too | 6/1314, 20% | 3/1336, 16% | 5/1454, 20% | 8/1257, 25% | 4/1470, 15% | 3/1406, 21% |

One boot check with the fades had 10 of 68 pictures late in "Live@0" (0 of 64 before), idle 9%
(16%). The soak doesn't show it. Not looked into; see whether it comes back.

## Done, not compared with the game

- **Sounds that get louder nearby**: `port/common/sfx_near.c`, written from 0NIGHTS
  `0x0600E890`-`0x0600EAA2`. Called by wind currents (`wind.c`), the humming model
  (`solids.c`), and Alps' waterfall, Ocean's geyser and Magnet's magnets (`stage.c`). In the
  attract demos the game asks for these sounds and plays none (`snd_play_positional` returns
  at once while `GBR_DEMO_MODE` is negative), so `tests/test_sfx_port.py` leaves control
  number 6 out, and the port does play them in its demos. Nobody has listened to them.
- **The music fades out** when a dream ends (`palace.c`, volume 1 at rate 16) and back in when
  live flight starts (`stage_start_live`).

## Not done

- Nearby sounds of objects the port doesn't have. All are asked for with
  `snd_calc_distance_volume` and `snd_play_positional`:

  | Object | Range, loudest | Voice, ticks | Number, bank, song |
  |---|---|---|---|
  | Frozen Bell, PRG2P `0x060B0D84` (sound at `0x060B0EE6`; only while its word +10 is not above 0) | 0x7F, 116 | 2, 60 | 2, 3, 10 |
  | Ocean's waterfall, PRG4P `0x060B0A1C` (handler `0x060B0A2C`) | 0x180, 127 | 3, 60 | 6, 3, 10 |
  | Magnet's spinning model, handler PRG6P `0x060BB1BE` | 0x80, 127 | 3, 48 | 6, 3, 16 |
  | Magnet, PRG6P `0x060BC614` (handler `0x060BC6D0`) | 0x80, 127 | 3, 30 | 6, 3, 6 |
  | A falling model, `func_06035108` | 0x80, 114 | 1, 30 | 7, 1, 56 |
  | `func_06010DE4`, which follows the player while `D_060DB560` is negative | 0x80, 127 | 3, 90 | 6, 3, 10 |

  Ocean's cave (PRG4P `0x060B02EA`) calls `snd_play_positional` with a loudness of its own:
  object byte 14 / 2 - 15, voice 4, 90 ticks, number 2, bank 3, song 15.
- Text and HUD layers (NBG2, NBG3) and messages on the main picture. Nothing started. The back
  layer is BG3 and the front one BG2, whose 256 colours take the background palette, so text
  is best made of main-engine sprites: OAM 0-123, tiles 0-447 of bank G and sprite palettes
  0-14 are free (`tint.c` has the rest).
- `func_06029518`, a second draw before NiGHTS' body when bit 1 of byte 1 at r12 is set
  (`player_draw.c`). Not started.
- Backgrounds at 60 a second (they move once a picture). Not started.
- Driver commands 3, 4 (pause, continue) and 6 (stop all).

## Known differences

- Master brightness has 16 steps: offsets of up to 7 of 255, which stand for long stretches in
  some stages, don't show. Colour offset B, for the backgrounds alone, only darkens, and the
  front layer is hidden meanwhile.
- In the fast renderer the far ear's filter (a low-pass, 2 dB down up to 1 kHz) is a plain gain.

## Learnt about the original

- The fades write on logic ticks only (GBR+0x6E is 0). Every demo opens from -252 to 0 in 4s
  over ticks 2-66, cuts near ticks 360 and 600 (-248 to 0 in 8s), whitens from 239 down to 15
  by 16 a tick and stays at 15, and darkens from tick 3470 on.
- The palette animations of Alps (`0x060CAA00`) and Magnet (`0x060CA600`) were already ported:
  `sky_palette_update` is exact in `tests/test_sky_port.py` and `sky.c` sends the front layer's
  palette as it changes. Whether both are the front layer's palettes on the DSi wasn't checked.
- The level offset reaches the notes of all channels of a number, unlike the driver's pan.
- `tests/object_trace.py` doesn't record positional or volume calls.
- Mystic Forest has a warp the port lacks (PRG3P `0x060B0948` and after): it fades out over 8
  ticks and moves NiGHTS to a fixed place.

## Next, in order

1. Compare `sfx_near` and `sfx_near_tick` with `0x0600E968` and `0x0600E8D0` in tools/sh2sys,
   called directly with random places, cameras and voices. Then listen on the DSi.
2. Look at the fades on the DSi beside the Saturn's:
   `PARITY_SERIES="807 4 6" python3 tools/parity_frames.py OUT --stages 0` (whitening), ticks
   near 380 (cut) and 21 (opening).
3. The text and HUD layers, the messages first.
4. `func_06029518`.
5. The objects in the table above, with their sounds.
6. Backgrounds at 60 a second, only if land and sky stay in step (`port/dsi/landview.c` sends
   each picture's sky with its 3D list).
