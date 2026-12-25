# Front end: where it stands

The title and the dream select are ported; the DSi ROM boots into the title. The results, the records,
the dream data and the diary are not started in C; what is known of them is below.

## What works

| Part | Files | Checked by |
|---|---|---|
| The title's logic: fade, blink, "press start button", sparks, demo timer, Start | `port/common/title.c`, `front_gfx.c` (fades, animation scripts, random numbers, pad), `front_bg.c` (VDP2 memory, registers, rows of dots) | `tests/test_front_port.py`: 724 pictures and 97,145 sprites the same as the game's, with map, colours, registers, spark textures and fade |
| The title on the DSi | `port/dsi/front.c` (the screen), `front_view.c` (backgrounds, brightness), `front_gx.c` (VDP1 commands in 3D), `port/common/front_shrink.c` (704x224 to 256x192 by averaging) | `make dsi-check`: two shots looked at by eye; at most 1.9 ms a picture, 0.36 s to draw the whole screen |
| The dream select's logic: the arc, left and right (held down too), choosing, back to the title, the clouds' and the icon's pulse, stars, score, grade badge, the two children and the camera between them | `port/common/select.c` | `tests/test_select_port.py`: 437 pictures and 124,907 commands the same as the game's, with words, colours, registers, textures, Gouraud colours, fade and sounds |
| The dream select on the DSi | `port/dsi/front.c`: clouds behind, words in front, the rest in 3D | `make dsi-check`: shots `select_claris` and `select_elliot`, and the time a picture takes |
| Title -> demo -> title, title -> select -> dream -> select | `run_title`, `run_demo`, `run_dream`, `play_game` in `port/dsi/main.c` | `mode_check` in the boot check runs title -> demo -> title (17.9 s, then 63.2 s of Spring Valley; result ok). Nothing presses buttons on the DSi in the checks, so Start at the title and choosing a dream aren't in them |
| The game's title, select and play in the emulator, with a pad | `tests/front_sys.py`; pictures with `tools/satframe.c` (704 wide too) | looked at by eye |

Every ported dream is open in the select (Twin Seeds isn't there). A, Y or Start chooses, B goes back to the title,
and Select in a dream comes back to the select, on the same dream.
`panel_init` and `hud_open` take NULL for the night sky without counts.

## Known differences

- The DSi darkens in 16 steps by multiplying (master brightness); the Saturn subtracts in 256.
- The title is silent. Its one sound is `snd_seq_start(7, 1, 0)` on Start. TTLSND has effect banks but no
  sequence file, and `snd_stage_load` wants one of six stage names with a `*SEQ` file, so it needs a way to
  load a bank alone. `title.c` already calls `sfx_play`, which goes nowhere until then.
- The demos go through the game's list, skipping the dreams that aren't ported (1 and 3). Movies are skipped.
- After a dream ends, Start still starts it again: there are no results to go to.
- The dream select's badge, drawn one dot wide behind the title as it fades, is left out.
- The select's sprites are added to the clouds on the Saturn (CCCTL 0x0141); on the DSi they cover them.
- "Dream data" (X) and "select diary" (Z) aren't there, and neither are their hints on the DSi.
- Scores and the last dream chosen last until the console is off: nothing is saved yet, and no dream's score is
  written to `select_record.best` until there are results. Every dream shows 0 and the lowest grade till then.
- The children start their standing over as the select opens; on the Saturn they have stood since the title.

## The original: what isn't in the other docs

Addresses from 0x060C0000 are in SEL.BIN, which is loaded there; its entry is 0x060C011C.

**Emulator.** Start in mode 2 with a new save (`func_0604A8EC`, `func_0604AA08`; pointer `D_060CB014`), not in mode
14, which needs the BIOS. The vblank handlers must be set up (`func_060044C4`, r4 = 1) or the pad is never read. Mode
16 (movies) crashes. Drawing happens on the second of a picture's two ticks, and the pad is read between them.

**Fades** (`func_06032F74` and after): fields +2 value, +4 step, +6 ticks. The first tick only sets it up. 06032F74 in
(-256, +4, 64), 06032F94 in (-256, +8, 32), 06032FB4 out (0, -2, 128), 06032FD4 out (0, -8, 32).

**Leaving the title.** `D_06046160` lists six demo stages: 0, 6, 1, 4, 2, 3. Start runs `func_060459A8`, waits 48 ticks
(`D_060459E8`), and loads SEL (`load_sel_program`) for `func_06045F0C`.

**Dream select** (modes 5 and 7), read from the code and only partly seen running:

- Setup, 0x060C011C: SELECT_S to 0x00200000, and from it 0xE200 bytes at 0x0020BA00 to VDP2 0x60000 and 0xBA00 bytes at
  0x00200000 to VDP2 0x70000; SELECTH to 0x06080000; SELECT to 0x00200000. CD track 17 (`func_06006A7E`).
  Then 128 stars (0x060C0434) at random x % 352, y % 224, one of 16 animations from 0x060C141C.
- Pad, 0x060C0000: held at 0x060C00C0, pressed at 0x060C00C2; a held direction repeats after 30 ticks, then every 10.
- Main handler, 0x060C0460: object +7 state, +8 ticks to wait (60 at first), +10 mode, +20 the dream's place in the
  list, +64 the sphere, +68 the save slot. Left and right (0x060C0634) step to the next open place, sound (7, 1, 1).
  Pad bit 0x100 goes to 0x060C202C and 0x400 to 0x060C15CC, both with sound (7, 1, 3) and a fade out: these are the
  dream's data (X) and the diary (Z), but which is which wasn't checked.
  B, or 0x4650 ticks without a button, leaves for 0x060C15A4 (not followed further).
- Choosing, 0x060C06C8: A, C or Start; sound (7, 1, 2); `GBR_NEXT_STAGE` is the stage; after 60 ticks (0x060C0694) it
  goes on through `func_06045D8E`. For Elliot's dreams it swaps the two players' objects.
- Lists of eight places: 0x060C0844 has every stage (00 04 08 0C 0E 0A 02 06); 0x060C084C has the open ones, or -1;
  0x060C0854 whose dream it is (2 Claris, 1 Elliot). Bit 1 of `GBR_DEBUG_OPTS` makes the game use the first list: the
  constant that opens every ported dream can do the same. 0C and 0E (Twin Seeds) aren't ported.
- What is open, `func_06045B28`: each side's first dream always, the next two as the one before is cleared (grade >= 0
  at slot + 64), Twin Seeds once all three have a grade of at least 3.
- Saves: blocks at 0x002FF100 and 0x002FF880; five slots of 0x50 bytes at block + 0x528 (slot number `D_060CB003`);
  slot + 8 is the last place in the list, slot + 64 the grades.
- Screen: NBG0, 256-colour clouds with a palette that pulses every second picture (colours 0x100 to 0x1FF), behind;
  NBG2, text, in front. The rest is VDP1: about 18 sprites of 256 colours (35 KB), 118 stars of 16 colours from
  colour RAM, 70 distorted sprites, 70 Gouraud polygons; 65 to 75 textures. CCCTL 0x0141 adds. Colour offset -8.
  `front_gx.c` has these colour modes, but only the title's (mode 1) has been drawn with it.

**Results** `func_0603C35C` (mode 8) and **records** `func_06046214` (mode 11): not read yet.

## Next steps

1. Press Start on a DSi or in melonDS and see that the dream starts, and that Start in a demo returns to the title.
2. The title's sound: load TTLSND without a sequence; the select uses the same banks (songs 1, 2 and 3 of bank 1).
3. The results and grades, then the records; go to them from the dream's end state, and on to the select.
