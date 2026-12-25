# Front end: where it stands

The title, the dream select, the lost night's "Night Over" and the table of best scores are ported; the DSi ROM
boots into the title. The hints, the dream data and the diary are not started in C; what is known of them is below.

## What works

| Part | Files | Checked by |
|---|---|---|
| The title's logic: fade, blink, "press start button", sparks, demo timer, Start | `port/common/title.c`, `front_gfx.c` (fades, animation scripts, random numbers, pad), `front_bg.c` (VDP2 memory, registers, rows of dots) | `tests/test_front_port.py`: 724 pictures and 97,145 sprites the same as the game's, with map, colours, registers, spark textures and fade |
| The title on the DSi | `port/dsi/front.c` (the screen), `front_view.c` (backgrounds, brightness), `front_gx.c` (VDP1 commands in 3D), `port/common/front_shrink.c` (704x224 to 256x192 by averaging) | `make dsi-check`: two shots looked at by eye; at most 1.9 ms a picture, 0.36 s to draw the whole screen |
| The dream select's logic: the arc, left and right (held down too), choosing, back to the title, the clouds' and the icon's pulse, stars, score, grade badge, the two children and the camera between them | `port/common/select.c` | `tests/test_select_port.py`: 437 pictures and 124,907 commands the same as the game's, with words, colours, registers, textures, Gouraud colours, fade and sounds |
| The dream select on the DSi | `port/dsi/front.c`: clouds behind, words in front, the rest in 3D | `make dsi-check`: shots `select_claris` and `select_elliot`, and the time a picture takes |
| "Night Over": the words opening out of a line, the fades, closing on a button or after 300 ticks | `port/common/night_over.c`, 60 pictures a second as in the game | `tests/test_scores_port.py`: 657 pictures the same, with the words' corners and dots, sky, colours, registers, fade |
| The best scores: a new save's five, a new one put in its place, both pages | `port/common/scores.c` | `tests/test_scores_port.py`: three dreams' results, every entry and pattern name, and every cell's dots and colours |
| After a dream on the DSi: a lost night -> "Night Over" -> select; a cleared dream -> its demo with the table on the lower screen (A or Y turns the page, Start leaves, A + Start plays it again) | `run_night_over`, `run_scores` in `port/dsi/main.c`, `panel_scores` in `port/common/panel.c` | `make dsi-check`: shots `night_over`, `scores`, `mares` |
| The save: best scores, table and last dream on the SD card, `nights/save.bin`; written between screens when something has changed (4 ms in melonDS), read at boot | `port/common/save.c`, `plat_save_*` in `port/dsi/platform_dsi.c`, `front_save` in `port/dsi/front.c` | `tests/test_save_port.py`; `make dsi-check` writes and reads a file; a save written in one run was read by the next |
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
- On the Saturn a lost night goes on to a hint (mode 18) and then the title, and the table to SEGA's logo and the title;
  here both go back to the dream select.
- The table comes right after the fourth mare, without a boss: no Nightmaren's picture and no multiplier for the player's
  own row, and the best score counts without a win (`func_0601E8AC` wants one). The longest link isn't kept.
- The Saturn has the table over the demo, and B hides it; on its own screen it needs no hiding. Its columns are closer
  together, as 256 dots have no room for the gaps.
- Neither screen has its CD track (6 or 7 for a lost night, 18 or 19 for the table); the demo has the dream's music.
- The dream select's badge, drawn one dot wide behind the title as it fades, is left out.
- The select's sprites are added to the clouds on the Saturn (CCCTL 0x0141); on the DSi they cover them.
- "Dream data" (X) and "select diary" (Z) aren't there, and neither are their hints on the DSi.
- One save slot, "NIGHTS": the Saturn has five and asks which. Without an SD card, or one the emulator gives, scores last
  until the console is off. The file has the port's own form, not the Saturn's backup memory's.
- A save that is damaged, or of another version, is replaced by the next one written.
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

**After a dream.** `func_06033970` (mode 6) is the lost night: OVER.BIN has the sky (0x00200804, 256 colours at 0x00208404)
and the words (0x00208614, 208x68). It hands over to mode 18 (`func_0604DEA0`, the hints: HINT*.BIN, which one
`func_0604DF68` says), and that to the mode in `D_0604DBB8`. After a boss 0x06033F58 goes to mode 13 with
`D_060D9074` = -1: `func_0602B500` then loads the dream's demo and starts `func_06046620`, the table
(`func_06046784` totals, `func_06046B74` by mare, `func_06046B04` its buttons). Mode 8 (`func_0603C35C`) is the same table
on black, and nothing seems to go to it. Mode 11 (`func_06046214`) is SEGA's logo, not records.

**The hints** (read, and mode 18 watched in sh2sys; not in C yet). `func_0604DF68` puts the page in `D_0604DBB7`: 0-21, + 64 for
English, negative for none. For a night lost before the boss only the first dreams (stage 0 and 6) have one: 21 if the child
never became NiGHTS (`D_0604DBB5`), else 0 with one mare done or none (GBR + 0x17), else 16 if the locked palace threw the child
back (`D_0604DBB6`), else 17 if the mare's Ideya is free (`play_state` + 9 >= 0), else 19 as the child and 18 as NiGHTS. The flags
are cleared as a dream loads (`func_0604DE7C`). Page n is in file n / 5 (`hint_names_e`, 0x06007A94), read to 0x06080000;
`D_0604DD1C` + 16 * n is {dots (0x10000 bytes to VDP2 0), 256 colours (to colour RAM + 0x800), 32x32 names (to 0x58000, + 0x4000),
handler}, all on NBG0 with stage 0's registers (`vdp2_apply_stage_regs`). One tick a picture: from white in 64, then 1080 or until
a button is held, then 128 to black, and the next mode at picture 1276. Without a page: white to black in 64, the next mode at 66.

**The save.** At block + 0: per dream four mares' best points and links (8 bytes each); + 0x100: per dream five
entries of 24 bytes {slot or name, boss, multiplier in tenths, longest link, total, four mares}; + 0x4C0: the longest links
by boss. `func_0604A8EC` makes a new one. A boss's result is worked out from 0x0601BD34 on, from the time left.

## Next steps

1. Press Start on a DSi or in melonDS and see that the dream starts, and that Start in a demo returns to the title.
2. The title's sound: load TTLSND without a sequence; the select uses the same banks (songs 1, 2 and 3 of bank 1).
3. The hints after a lost night: all that is needed is under "The hints" above. Then the save slots and names.
