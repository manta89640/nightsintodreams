# Sound data (`*SND`, `*SEQ`), the music player and the sound effects

The Saturn plays sound on the SCSP under Sega's 68000 sound driver (`SDDRVS.TSK`, a build
tagged `Ver-3.1 NIGHTS`, June 1996). The port doesn't run the driver: `port/common/snd.c` is a
port of the driver's music logic on a software model of the SCSP. Both halves are checked
against the real driver running on an emulated 68000 and SCSP ([Checking](#checking)). That
player is exact and slow; what the DSi plays is [the fast renderer](#the-fast-renderer),
`port/common/snd_fast.c`, on the same driver logic.

The file layouts follow Sega's standard driver formats as implemented by
[VGMTrans](https://github.com/vgmtrans/vgmtrans) (`src/main/formats/SegSat`); what the driver
does with them is from its disassembly, and addresses below are in `SDDRVS.TSK`. Everything is
big-endian.

## Files

| File | Loaded to | Holds |
|---|---|---|
| `<stage>SND` (`FORESND`, ...) | sound RAM `0xA000` | area map, sound-effect tone banks and sequences, the stage's music tone bank, the effect (DSP) program |
| `<stage>SEQ` | LWRAM `0x00200000` | a copy of the area map, then the stage's music: one sequence bank per part and variant |
| `SDDRVS.TSK` | sound RAM `0x0000` | the 68000 driver |

## Songs: parts, variants and the playlist

A stage's music is not one sequence. It is 5 to 7 **parts** played one after another, and every
part exists in four **variants**, which the game draws between as the stage's mood changes
(`snd_reroll_tone_variants`). `<stage>SEQ` holds them back to back from offset `0x1000`: part 0's
four variants, then part 1's, and so on (`snd_tone_bank_table`). `FORESEQ` has 5 parts (20
sequence banks), `ALPSSEQ` 7 (28), the others 6 (24).

When a stage loads, `snd_upload_area_map_tones` copies one variant of each part into sound RAM,
to the sequence slots the area map lists for bank 0 (type 1, id 0), in order. Variant *v* of a part
is the sequence `snd_variant_order_table[stage][v]` of its four.

To start the music the game writes a **playlist** to sound RAM `0x7C0` (`func_06032608` and the
functions after it, one per stage) and starts sequence control number 0. This driver treats
number 0 specially (`0x58E2`, `0x5C80`): it plays the bank 0 sequences the playlist names.

| Playlist byte | Meaning |
|---|---|
| `00`–`7F` | play this part |
| `80 n` | go on from playlist entry *n* |
| `81`–`FE`, `n` | repeat: go back to entry *n*, the low 7 bits times in all |
| `FF` | no more parts: play on to the end of this one |

| Stage | Playlist | |
|---|---|---|
| ALPS | `00 01 02 03 04 05 06 80 00 FF` | |
| SNOW, RUBB, MAG | `00 01 02 03 04 05 80 00 FF` | |
| FORE | `00 01 02 03 04 80 00 FF` | |
| SEA | `00 01 02 03 04 05 80 01 FF` | part 0 is an intro, played once |

The first part is played from its start, set-up events included. The playlist is read at every
loop mark (`82`) of the track: the part it names is entered just after that part's own first
loop mark, so only the first part's set-up (bank, program, volume) is ever played. At each loop
mark the driver also forgets the pans set by controller 10.

A part's tempo events are its length (a second event after as many ticks as the part has), and
every part of a stage has the same tempo. In playlist mode the driver reads the tempo once.

## Area map

8-byte entries from the start of the file, ended by `0xFFFF`:

| Byte | Meaning |
|---|---|
| 0 | high nibble: type (0 tone bank, 1 sequence bank, 2 DSP program, 3 DSP work RAM); low nibble: id |
| 1–3 | sound RAM address |
| 4 | `0x80` (loaded) |
| 5–7 | size |

Tone banks 1–3 with sequence banks 1–3 are the sound effects: banks 1 and 2 are the same in
every stage (74 and 2 songs), bank 3 is the stage's own (14 to 23 songs). Tone bank 0 is the
stage's music, DSP program 0 its reverb.

## Tone bank

| Offset | Size | Meaning |
|---|---|---|
| `+0` | u16 | mixer tables (18 bytes each); also the end of the voice table, so voices = (this − 8) / 2 |
| `+2` | u16 | velocity tables (10 bytes each) |
| `+4` | u16 | pitch envelope tables (10 bytes each; no music voice uses one) |
| `+6` | u16 | vibrato tables (4 bytes each) |
| `+8` | u16[] | voice offsets |

A voice is a 4-byte header (bend range in semitones, portamento, layer count − 1, volume bias)
and then 32-byte layers. A note plays every layer whose key range holds its key, one slot each.

| Offset | Meaning |
|---|---|
| `+0`, `+1` | lowest and highest key |
| `+2` | bit 5: the level follows velocity and volume even if the layer is heard only through FM; bit 6: software vibrato; bit 7: pitch envelope. The low bits go to the slot's SBCTL/SSCTL. |
| `+3` | bit 4: 8-bit PCM (else 16-bit); bits 5–6: loop (0 off, 1 forward; the music uses no other); bits 0–3: sample address bits 16–19 |
| `+4` | sample address bits 0–15, relative to the tone bank |
| `+6`, `+8` | loop start, loop end (samples) |
| `+10` | AR bits 0–4, EGHOLD bit 5, D1R bits 6–10, D2R bits 11–15 |
| `+12` | RR bits 0–4, DL bits 5–9, KRS bits 10–13 |
| `+14` | non-zero: the modulation wheel switches this layer's vibrato; bit 7: the hardware LFO starts with no depth |
| `+15` | total level (0.375 dB a step) |
| `+16` | FM: modulation level (bits 12–15) |
| `+20` | the slot's LFO register |
| `+22` | DSP send: input (ISEL) and level (IMXL) |
| `+24` | direct send level (bits 5–7) and pan (bits 0–4) |
| `+25` | unity key: at this key the sample plays at 44.1 kHz |
| `+26` | fine tune (signed, 1/256 semitone) |
| `+27`, `+28` | FM: which layers of the voice modulate this one (bit 7: by their sample of this period) |
| `+29`–`+31` | velocity, pitch envelope and vibrato table numbers |

Bytes +2 to +13, +16, +20 and +22 are images of slot registers: the driver adds the bank's
address to +2..+5 and writes them as they are (`0x37FE`).

## Sequence bank

A u16 song count, then u32 song offsets from the bank start. A song:

| Offset | Meaning |
|---|---|
| `+0` | ticks per quarter note (480 in the music) |
| `+2` | tempo event count |
| `+4` | offset of the track (= 8 + 8 × tempo events) |
| `+6` | offset of the first tempo event inside the loop |
| `+8` | tempo events: u32 ticks since the previous one, u32 µs per quarter note |

One track carries all 16 channels. Every event's delta comes *before* the event: the driver
reads one event ahead and holds it until its delta has passed (`0x51FA`).

| Event | Bytes | Meaning |
|---|---|---|
| `00`–`7F` | st key vel gate delta | note on, channel = st & 15; st bit 6 is gate bit 8, bit 5 is delta bit 8. Bit 4 would make it a channel past the 16th: dropped |
| `Bx` | ctl val delta | controller. Bit 7 of ctl: dropped |
| `Cx` | prog delta | program (voice in the channel's tone bank); also resets the bend |
| `Dx` | x delta | channel pressure (ignored) |
| `Ex` | val delta | pitch bend, (val << 7) − 8192 |
| `81` | u16 target, count | call: play `count` events at track + target, then return |
| `82` | delta | loop mark (see the playlist; in an ordinary sequence the first marks the loop start and the second jumps back to it) |
| `83` | | end of track |
| `88`–`8B` | | add 512, 2048, 4096, 8192 to the next note's gate |
| `8C`–`8F` | | rest 256, 512, 2048, 4096 ticks |

Controllers the music uses: 1 modulation wheel, 7 volume, 10 pan, 32 tone bank (which also
resets program, volume and bend), 64 sustain. The driver also knows 11 (expression).

## What the driver does

### Timing

Two SCSP timers run the driver. Timer B interrupts every 88 samples (2 ms) and steps the
sequencer (`0x4C8E`): first the note offs that are due, then the track. It counts ticks in 24.8
fixed point, `512000 / (µs per quarter / ticks per quarter)` to the period (integer divisions),
so events land on 2 ms steps without drifting. A note's gate runs from the note's own time, not
from the step it was played on.

The main loop polls timer A (179 samples) and on each period refreshes the pitch of 8 slots, so
a slot's bend and vibrato are updated every fourth pass (`0x140E`), and only while its key is
held. The sequencer interrupt clears timer A's flag along with its own, so about one period in
four is lost: on the reference the passes come 245–249 samples apart on average over the six
songs. The player uses 246.

The 68000 is slow next to all this. Setting a note up takes it about 24 samples, so the notes of
a chord start a few milliseconds apart, and on busy beats the sequencer interrupt takes longer
than its timer's period, which then restarts late: the Saturn plays 0.05–0.4% slower than the
tempo arithmetic says (timer B averages 88.05–88.39 samples). The player does neither.

### Slots

The driver keeps its 32 slots in a queue (`0x36DA`, `0x3BE0`), initially 0, 8, 16, 24, 1, 9, ...:
held notes from the tail to the head, then the free slots. A note takes the slot at the head for
each layer; a note off moves its slots to the end of the free ones, so the slot freed longest ago
is reused first and release tails ring as long as possible. With none free, the longest-held
slot is taken. A key struck again while still held keeps its slots. Under the sustain pedal a
note off still keys the slot off; the pedal only keeps the slot from being reused.

### Level

Level is worked out in the SCSP's total level steps (0.375 dB), not as a linear gain (`0x38BA`):

1. the velocity goes through the layer's velocity table (up to four segments, each with a slope):
   `curve`, 0–127. ALPS: min(127, 80 + velocity / 2).
2. `level = ((curve + 1) × (256 − layer TL) − 1 >> 8) + 1`, 1–128
3. `volume = (((controller 7 + 1) × (controller 11 + 1) − 1) >> 7) + 1`, 1–128 (128 after a bank select)
4. `loud = (level × volume − 1) >> 6`, plus the voice's volume bias, 0–255; `TL = 255 − loud`

So at full level volume 100 is 20 dB down from 127. A layer that is
heard only through FM (no direct send, no DSP send, byte +2 bit 5 clear) keeps its own TL
whatever the velocity and volume. A volume change re-levels every slot of the channel at once.

### Pan

Controller 10 gives the SCSP's DIPAN: `p = value >> 2`; `p − 16` if p ≥ 16 (left side cut, 3 dB
a step), else `31 − p`. Once a channel has had one, it replaces the layer's own pan for new notes
until the next program change or loop mark.

Notes already sounding are meant to follow, but the loop that does it (`0x3360`) is broken three
ways. It looks for the channel's own block where a slot holds its sequence's, so only channel 0
ever matches. It tests a byte for "leave this slot alone" after halving its offset, so it tests
the wrong byte. And when that test says no it carries on from the halved offset, out of step
with the slots, matching and writing whatever lies there: a slot can miss its pan, and another
get the pan written into some other register (seen on the reference: a loop end address). The
player does the same, from the same work area contents.

The sequencer interrupt only queues events for the main loop, but deals with a loop mark as it
reads it, one event ahead. So a pan set by the last event before a loop mark is not forgotten:
it is set after the mark has been dealt with, and lasts into the next part.

### Pitch

From `0x1486`–`0x14EE` and `0x3A6C`:

1. `pitch` = the channel's bend (8.8 semitones, from the bend value and the voice's bend range,
   `0x353C`) + software vibrato + the layer's fine tune.
2. `index` = ((`pitch` >> 8) + key + 96 − unity key) & 255.
3. The byte at `0x3FE4 + index` gives OCT (high nibble, signed) and the note (low nibble).
   Indexes 0–191 cover −8 to +7 octaves around the unity key. Past +95 semitones the driver
   reads on into unrelated data, and some FM modulators depend on that: their unity key is 0, so
   melody notes land there, back near octave 0.
4. FNS = the byte at `0x40A4 + ((note << 8 | (pitch & 0xFF)) & 0xFFE) / 2`, plus 256 for each of
   the thresholds 495, 899 and 1241 it reaches (the table is 1024 × (2^(n/12) − 1)).

So the port reads both tables from the user's `SDDRVS.TSK` (`snd_driver`). At note on only the
fine tune is in; the pitch pass adds the bend when it differs from what it last wrote for that
slot.

The software vibrato (layer byte +2 bit 6; MAG and RUBB) is a triangle wave the pitch pass adds,
set up from the bank's 4-byte table: delay, rate, period and fade-in, each squared (`0x3AFA`,
`0x1504`).

### FM and the LFO

A slot's FM inputs are two entries of the SCSP's stack of the last 64 slot outputs, picked by
MDXSL and MDYSL relative to its own position. The driver sets them at key on from layer bytes
+27 and +28: the distance to the slot that layer of the same note got (`0x378E`, `0x37C8`). In
the music the first layer of an FM voice feeds back into itself and modulates the second, which
is the one heard.

The modulation wheel (`0x311A`), at 64 and above, gives the hardware LFO of a layer with byte
+14 set its depth and lets its software vibrato run; below 64 it takes them away.

## The SCSP

`snd.c` models a slot from its registers, a sample at a time like the chip (after Mednafen's
SCSP, which it matches sample for sample; the code is not Mednafen's):

- envelope: a 10-bit attenuation. Rates below `0x18` step once every 2^n samples (odd rates on
  three of every four such periods), faster ones every other sample by bigger steps; an attack
  closes a fraction of what is left, from 60 dB down. Key rate scaling adds KRS + OCT to the rate.
- envelope, total level and tremolo add up, 6 dB every 64, and scale the sample.
- 14-bit phase fraction, linear interpolation with a 6-bit fraction.
- FM: two stack entries move the read position; outputs reach the stack four slots late.
- LFO: an 8-bit counter per slot, as pitch (saw, square, triangle, noise) and as attenuation.
- direct send (6 dB a step) and pan (3 dB a step), DSP send, and the 16 DSP outputs returned
  through slots 0–15 at the level and pan of the bank's first mixer table.
- the effect DSP: the stage's own 128-step program (75–87 steps used) over its delay memory.

Not modelled: reverse and alternating loops (played forward; no music voice has one), the
sample XOR bits, CD audio input, slot monitor, DMA, MIDI.

## The port's player

`snd_banks_parse` reads a `*SND` file; `snd_song_start` takes the parts' sequence banks and the
playlist; `snd_render` produces 44.1 kHz stereo. It is integer-only once started.

    python3 tools/snd_render.py ALPS                # the song -> build/sound/ALPS.wav
    python3 tools/snd_render.py ALPS --variant 2    # another variant of every part
    python3 tools/snd_render.py ALPS 5              # one sequence looped alone -> ALPS_05.wav
    python3 tools/snd_render.py ALPS --list         # sequences: part and variant
    python3 tools/snd_render.py ALPS --stems        # one WAV per channel
    python3 tools/snd_render.py ALPS --dry          # without the effect DSP
    python3 tools/snd_render.py ALPS --reference    # by the real driver (see Checking) -> ALPS_ref.wav
    python3 tools/snd_render.py ALPS --fast         # by the fast renderer, as the DSi plays it -> ALPS_fast.wav
    python3 tools/snd_render.py ALPS --fast --rate 21818    # the same at another output rate

    python3 tools/snd_render.py ALPS --effects       # every sound effect of the stage over the song
    python3 tools/snd_render.py ALPS --effects-only  # the same, without the music

`snd_effect_start` and `snd_effect_stop` play [the sound effects](#sound-effects).

### Cost

The player does what the SCSP does, a sample at a time for all 32 slots and every DSP step, and
that is far more than a DSi can do in real time. Measured on the ALPS song (27 of 32 slots
reading samples on average, because release tails ring down to -90 dB; 92 DSP steps a sample):

- on the development host, 2.9% of one core with the DSP and 1.25% without: the DSP is over
  half of it.
- for the DSi, counted as the ARM instructions `make dsi`'s compiler spends on each source line
  times how often the line runs: about 14,000 instructions a sample for the slots and 12,000 to
  14,000 for the DSP, 1.2 G a second in all. The count is on the high side (a line's
  instructions are all counted whenever it runs), but the DSi's ARM9 has 134 M cycles a second
  for everything.

Measured on the DSi build in melonDS, a second of ALPS takes it 11.3 s. So this is the
reference player for the port, and the DSi plays the fast renderer.

## Sound effects

The game asks for an effect with `snd_seq_start(ctl, bank, song)` (`0x0600E4C4`) and ends
one with `snd_seq_stop(ctl)` (`0x0600E4F6`). Each queues a 16-byte host command for the
68000: command 1 (sequence start) with the sequence control number, the sequence bank and the
song, and a priority byte of 0; command 2 (stop) with the number. Sound is off when GBR+0x6B
is negative, and then starts are dropped (stops aren't). The game keeps number 0 for the music;
the player's sounds use 1 (most), 3 (NiGHTS' dash in another form), 4 and 5; the stage's
objects use the others.

The driver keeps eight sequence controls (96 bytes each), each playing one sequence with its
own 16 channels (0x200 bytes each from 0x7000). What the port does, from `SDDRVS.TSK`:

- **Start** (`0x1B7E`, `0x4DC0`): the song from the first area map entry for the sequence bank
  (`0x22CC`); a number that is playing is stopped first. Its channels keep what the last
  sequence on the number set them to (all start on tone bank 0 when the map loads, `0x3DAE`):
  every effect begins by selecting its tone bank, which also resets program, volume and bend.
  The first event is read at once and played at the next sequencer step.
- **Stop** (`0x5844`, `0x4F66`): the notes waiting for their note offs get them at once.
- **Tempo**: unlike the music's, an effect's tempo events are followed: each lasts its count
  of ticks, then the next is read, and after the last the loop's first (header word +6), if the
  song has a loop (`0x50D8`, `0x5A5C`). The first loop mark marks the loop, every later one
  goes back to it (`0x5D66`). At the end of its track a sequence waits for its notes to end.
- **Slots**: all eight share the 32 slots and the queue. The priority byte isn't used: a note
  takes a free slot or the longest-held one, the music's or an effect's, so effects take the
  music's slots and the music takes them back. A key struck again on a channel keeps its slots
  only within its own sequence. The 32 note offs waiting are shared too; with none free a note
  is never let go and its sequence never ends.
- **Controllers** act on their own sequence's notes (volume, modulation, sustain). The pan bug
  (see [Pan](#pan)) compares a slot's block with the sequence's block plus the channel's, so it
  takes channel 0's notes of any sequence.
- **Pitch envelopes** (layer byte +2 bit 7; effects only): a 10-byte table from the bank's
  word +4: a delay, a starting level, three rate and level pairs and a release pair. Levels go
  through the driver's table at `0x4900` (signed, 8.8 semitones), rates are squares (`0x46CA`);
  the pitch pass moves the level by the rate until it reaches the next level (`0x15AC`). A rate
  of 0 skips its pair, or, if its level isn't 0, takes the level as the rate and the next byte
  as the level. The release pair is set up and never moved through: the pass leaves notes that
  have been let go alone.
- **A queue slip** (`0x3A2E`): setting a layer with software vibrato up reuses the register
  that holds the driver's place in the slot queue, so the note's next layer takes the queue's
  second entry from the start of its array, whatever slot that holds. The music never has a
  layer after one with vibrato; some effects do.
- While a slot is set up for its next note, its new address's high bits meet its old one's low
  bits for a sample or two, and it can read from anywhere in sound RAM: the DSP's delay memory
  (the player reads its own) or the driver's (its code, from `SDDRVS.TSK`; its work areas, which
  change as it runs, read as 0).

The port's game code calls `sfx_play` and `sfx_stop` (`port/common/sfx.h`), with the game's
arguments, where the game calls the two; the platform routes them (`sfx_route`) to its player.

| Game call | Where | Port |
|---|---|---|
| `0x060235E0`, `0x0602363A`, `0x06023668`, `0x06023694` | the child's jump (by form; Rubber's) | `child_jump` |
| `0x06023764`, `0x06023790`, `0x060237C2` | a held jump's bounce on landing (stage 12's `0x060237EC` isn't ported) | `child_land` |
| `0x060241D2` | NiGHTS' dash | `flight_dash_step` |
| `0x0602427E`, `0x0602429C`, `0x06024374`, `0x06024394` | its end | `flight_dash_stop`, `flight_triggers` |
| `0x06024B96` | the L+R loop | `flight_triggers` |
| `0x06032520` | the dream's opening stops number 2 | `opening_handler` |
| `0x06033370` | the Ideya closing in (the first one's object) | `ideya_handler` |
| `0x0603E486` | dualizing at the Ideya Palace | `palace_handler` |
| (listed as `SITES` in `tests/test_sfx_port.py`) | rings, links, chips and stars, the Ideya Capture, Soft Museum's objects and tricks, switches | `rings.c`, `score.c`, `stage.c`, `items.c`, `objects.c`, `capture.c`, `museum.c` |

Two more go straight to the driver: `sfx_transpose` (`func_0600E844`, a link's sound a note
higher each time) and `sfx_pan` (`func_0600E868`, 0x20 or 0x60 for the two channels links take
turns on).

Sounds that get louder nearby go through `sfx_near` (`port/common/sfx_near.c`, the game's
`snd_play_positional`), which sends the starts, level offsets and places below.

The other call sites are in game code the port doesn't have: the child's
footsteps by surface (`func_06025A4C` and after), the stage's objects, menus.
`tests/test_sfx_port.py` plays each normal stage's demo in the game (tools/sh2sys) and in the
port and holds the calls from these sites to the port's, tick for tick, over the ticks the
port is exact for (`tests/test_game_port.py`).

Not ported: the driver's detune, pause and continue (3, 4) and stop all (6). The game uses
them for the pause menu and leaving a stage.

## Volumes, fades and places

- **Volume** (command 5, `0x4FA6`): number, volume, rate. Every new note's velocity loses
  127 − volume; notes that sound keep theirs. With a rate the change is made in that many
  steps, one every 50 sequencer steps (a tenth of a second); a fade to volume 0 ends by stopping the
  sequence, and one given to a number at rest makes its next sequence fade in.
- **Level** (0x18, `0x5678`): a number and a signed offset, added to the loudness of its
  notes in total level steps (0.375 dB), at once for those that sound.
- **Places** (0x11, `0x20A0`): four bytes, 0x80 | place, for the effect program's inputs 1-4.
  Each input has four of the program's coefficients (from its header's byte `0x24` on): left
  and right as it is, and left and right through a filter that gives the sound of the far ear.
  The driver takes them from a table of 31 places at `0x4B96`: 0 left, 15 the middle, 30 right.

`tests/test_snd.py` holds all three to the driver (`snd_render.mix_script`): every note and
register the same, and the effect program's output sample for sample. The fast renderer makes
the far ear's filter, a low-pass 2 dB down up to 1 kHz, a plain gain.

## The fast renderer

`port/common/snd_fast.c` keeps the driver and sequencer of the exact player as they are (the
same code decides what every slot plays) and replaces the sample-at-a-time SCSP. `snd_fast_start`
takes the output rate, 8000 to 48000 Hz, and the `*SND` file again as 16-bit words in the
machine's byte order (`snd_fast_words`), which its loops read 16-bit samples from;
`snd_fast_render` produces stereo at that rate. It is integer-only once started.

It works a **block** at a time, one sequencer period (88 SCSP samples, 2 ms): the driver steps,
then each playing slot is mixed for the whole block.

- **Envelope and LFO** are brought to the end of the block by counting their clock ticks, so
  after every block each slot's registers, envelope and LFO are the exact player's, bit for
  bit. Attacks, which last a few samples, and the stretch where a decay reaches its decay level
  are stepped a sample at a time.
- **Level** between two block ends is a straight line. A block in which a note starts is cut in
  two after 22 samples, so an attack is as sharp as the SCSP's to within half a millisecond.
- **Ordinary voices** go through one loop each: read, interpolate, scale, add to the left,
  right and effect buses. The read position has 15 bits of fraction, more than the SCSP's 64ths.
  A voice is set up when one of its registers is written, not every block.
- **FM** slots, and the slots they listen to, are rendered at the SCSP's own rate, in the order
  they listen to each other, with the SCSP's stack delays (a slot hears another's output 0 to 3
  samples late) and its 64ths, then brought to the output rate between their samples. How FM
  sounds depends on that rate: the modulators here run far above their samples' own pitch.
- **The effect** is not run as a DSP program. All sixteen `*SND` files of the game have the
  same kind (`find_echo`, `find_tone` recognise it by its steps and take its coefficients): an
  echo, one delay line with two taps of 200 to 280 ms, each fed back through a low-pass,
  returned left and right; and in four of the six stages a two-pole low-pass on DSP input 5,
  through which an FM voice is heard. Both are rebuilt for the output rate with the same turning frequencies. A
  program that isn't recognised gives no effect.

What it does differently from the exact player, and so from the Saturn:

| | |
|---|---|
| Pitch refresh | The driver's pitch pass is made at the start of the sequencer period it falls in, up to 2 ms early. An LFO moves pitch and level once a block. |
| FM | The SCSP places the second of the two samples an FM slot reads by the *next* slot's fraction; that is left out. Between samples at the output rate it is a straight line, which at 32728 Hz takes up to 1.5 dB off an FM sound above 4 kHz. |
| Releases | A released note fades out over one block once it adds less than -48 dB of full scale to the mix; the SCSP lets it ring to -90 dB. |
| Effect | The delay memory holds 16-bit words, not the DSP's 16-bit floats. DSP inputs 1-4, which some sound effects send to, are placed left to right by coefficients of the program: an impulse on each finds what reaches the outputs, and a voice sending there adds that to its direct level, a sample or two early (`find_through`, `find_pan_gains`). |
| Sound effects | Their pitch envelopes and bends move the pitch at every pitch pass, which this makes at the start of its period: the phase of a sweep drifts from the exact player's, which a sample-against-sample comparison shows and the level doesn't. A decay is an envelope step or two out on 0.1% of the slots' states (not found why). |
| Time | Everything sounds one SCSP sample (23 us) late: FM needs the sample after to be brought to the output rate. |
| Not done | As the exact player: reverse and alternating loops. Noise, slots whose loop registers are out of order (the pan bug above writes one) and FM reads that leave the file go through a slow loop that follows the SCSP's rules. |

### How close

`tests/snd/fast.c` plays a song with both and measures; `tests/test_snd_fast.py` holds the
numbers to limits. Over the first 20 s of each stage's song:

| | ALPS | FORE | MAG | RUBB | SEA | SNOW |
|---|---|---|---|---|---|---|
| Slot registers, envelopes, LFOs differing after a block | 0 | 0 | 0 | 0 | 0 | 0 |
| At 44.1 kHz, sample against sample: the difference below the mix, dB | 35.4 | 32.9 | 37.4 | 32.8 | 36.0 | 29.2 |
| ...below the worst single channel, dB | 16.1 | 16.2 | 29.4 | 26.0 | 24.4 | 20.8 |
| At 32728 Hz: level in 100 ms windows, median, dB | -0.02 | -0.01 | -0.01 | -0.02 | 0.00 | 0.00 |
| ...5th to 95th percentile, dB | -0.10..0.01 | -0.09..0.04 | -0.04..0.02 | -0.12..0.02 | -0.02..0.04 | -0.04..0.01 |
| ...level from 4 to 12 kHz, dB | -0.09 | -0.19 | -0.12 | -0.29 | -0.10 | -0.09 |
| ...the difference below 8 kHz, resampled, below the mix, dB | 28.1 | 31.6 | 31.0 | 29.5 | 30.9 | 28.7 |

Level below 4 kHz is within 0.02 dB and the effect adds the same to the level within 0.01 dB
in every stage. Sample against sample, the timing of every note and its pitch are in the
figures: a note a sample out or a cent off would show. The channels that match least are FM:
the percussion in ALPS and FORE is FM driven far into noise, where any difference grows, and
matches in level and spectrum rather than in waveform. A channel alone also shows the two
things a mix hides: one FM channel of ALPS is 1 dB down (the fade takes the end of its long
releases, the straight line some of its top), and the FM lead loses 1.5 dB between 4 and 12 kHz.

With every sound effect of the stage played over the song (one each 150 ms, the test's
script), the level at 32728 Hz in 100 ms windows is within 0.01 dB at the median and -0.38 to
+0.14 dB from the 5th to the 95th percentile, of the mix and of the effects alone, and what the
effect DSP adds within 0.01 dB, in every stage.

### Cost on the DSi

Milliseconds of ARM9 per second of music, mean and busiest second of the first 8 s of each
song, on the DSi build in melonDS (the boot check prints them):

| Output rate | FORE | ALPS | SEA | RUBB | MAG | SNOW |
|---|---|---|---|---|---|---|
| 32728 Hz | 382, 452 | 387, 453 | 359, 424 | 306, 392 | 277, 380 | 252, 300 |
| 21818 Hz | 328, 390 | 318, 375 | 282, 335 | 244, 322 | 213, 301 | 194, 235 |

That is 30 to 45 times less than the exact player, and 25-39% of the ARM9 at the rate the
port plays at: **over the 25-30% the music was meant to cost** in every song but MAG and
SNOW, and in MAG's busiest seconds. This is a known cost. The rate is one constant
(`MUSIC_TIMER` in `port/dsi/music.h`): two thirds of it, the second row, brings every mean but
FORE's and ALPS's under 30%, at the price of what lies above 11 kHz and of the DS holding each
sample of a channel that isn't at its own rate. It stays at the mixer's rate until the game
loop is on the DSi and what it has to spare is known.

Where it goes, in ALPS, from a build with its parts timed: 17 ordinary voices about 37%, 6 FM
slots 30%, the echo and tone filter 10%, bringing FM to the output rate 5%, envelopes and
setting voices up each block 12%. An ordinary voice costs about 34 cycles a frame and an FM
slot 65 a sample, as melonDS counts: it charges 3 cycles for every access to main RAM and 1
for the fast memory, so the mixing loops and the buffers they work in are in ITCM and DTCM
(`SND_FAST_CODE`, `SND_FAST_WORK`), which took a sixth off. A real DSi's caches will count
differently; that has not been measured.

Sound effects add what their voices cost, and many are FM, which goes at the SCSP's rate. With
the test's script, an effect every 150 ms on all seven numbers (far more than a stage plays:
its demo has one or two a second), the mean is 514 to 626 ms a second at 32728 Hz and the
busiest second 783 to 983 ms: 4 to 6 FM slots more on average (attacks, which the effects
have many of, are stepped in a loop of their own: `attack_run`). The DSi plays [the
hybrid](#hardware-voices-the-dsis-hybrid) instead.

What the quick loops leave out goes sample by sample by the SCSP's own rules (`careful_slowly`),
at several times the cost: one voice is nothing, but effect 1F of bank 1, a chord of 8-bit FM
voices (seven at a time on average), took more than the whole ARM9 and stopped the game for up
to a second. 8-bit FM has quick loops now, which give the same samples. Of the stages' effects
none has more than two voices left on the slow path.

The renderer's output on the DSi is the host's: the boot check prints a sum of the samples of
each song's first 8 s, with and without the effects, and `tools/snd_render.py <stage> --fast
--seconds 8` (with `--effects`) prints the same.

### On the DSi

`port/dsi/music.c` plays the renderer's output through two of the DS's 16 sound channels, hard
left and hard right, at half level, each looping over a buffer of 16384 frames at the mixer's
own rate, 32728 Hz, at which a channel is played sample for sample, and the ordinary voices on
the other 14 ([the hybrid](#hardware-voices-the-dsis-hybrid)). The hardware doesn't say where
they are, but they run off the clock the system tick does, 16 ticks to a frame, so it counts.

A thread of its own, above the main loop's, renders: a thousand times a second it looks, and
when less than 24 ms is rendered ahead of the channels it renders up to 32 ms ahead. So a long
frame of the main loop (the boot check's busiest are 70 ms) can't run the channels into what
they played half a second before, which is heard as a skip; when rendering was the main loop's,
once a frame, it did at Forest's tick 1500. The landscape viewer, which plays its stage's song,
stops the music while it loads another stage.

`sfx_play` and `sfx_stop` come from the game on the main loop; they queue the effect for the
thread, which hands it to the renderer before it renders next, so the renderer is the thread's
alone. An effect is heard once what is rendered ahead has played: 24 to 33 ms after the game
asks for it (its hardware voices' events are timed to the same frames). The Saturn's is about
a frame.

## Hardware voices: the DSi's hybrid

The fast renderer can hand its ordinary voices (a sample read forward, no FM, nothing listening
to it) to a console's own sound channels (`port/common/snd_hw.c`, `snd_fast.hw`). It keeps the
driver, the envelopes, FM and the effect, and what it can't hand on it still mixes; for each
voice it hands on it writes events timed in its own output frames: start a channel on a sample
at a volume, pan and rate; set the volume and pan; set the rate; stop. The DS's channels play a
sample from a 4-byte-aligned address, its loop from a word, at a rate set by a timer of its
sound clock, with an 11-bit volume and a 7-bit pan, and no interpolation.

- **Samples**: every layer of the stage's tone banks is converted when the stage loads (70 to
  79 samples, 340 to 470 KB): silence before it so that its loop starts on a word, and its loop
  repeated (up to four times) until it is a whole number of words long. 16-bit samples become
  little-endian, 8-bit ones are already signed. A slot whose registers name no converted sample
  (the pan bug writes some) stays in the renderer's mix.
- **Level**: volume = (left + right) of the voice's level, pan = right / (left + right). The DS's
  pan puts a centred sound at half level on each side, so everything is played at half: the
  renderer's own output too (its two channels at volume 1024 of 2048). Set once a block (2 ms)
  from the level at its middle, when it changes. Rate: once a block when the pitch changes.
- **Channels**: a note starting takes a free channel; else the one of the quietest voice that
  has been let go; else the one of the voice that has sounded longest, as the driver takes
  slots. The voice taken from goes on in the renderer's mix from where it was, or stops if it
  has been let go and is 30 dB down. Over 20 s of each song, of the notes that got a channel:
  ALPS 583 of 1047 took one from another voice, FORE 78 of 520, MAG 460 of 755, RUBB 246 of
  658, SEA 352 of 774, SNOW 228 of 685; the renderer still mixes 0.1 (FORE) to 4.2 (ALPS)
  ordinary voices a block. With the test's effects, 306-584 of 909-1426.
- **The effect**: a channel's sound can't be had back, so a hardware voice's send to the effect
  DSP is still the renderer's to make. It makes it cheaply: every eighth frame, the sample
  nearest, a straight line between, nothing for a send 42 dB down. Without the sends the
  effect of MAG, RUBB, SEA and SNOW all but goes (MAG adds 0.05 dB instead of 0.60); with them
  it adds 0.05-0.25 dB less than the exact player's, its first echo of those voices duller.
- **FM** is worked out every other SCSP sample, each held for two (`snd_fast.fm_half`), and
  **the effect** runs at half the output rate (`snd_fast_effect_half`): on the fast renderer
  alone, FM at half rate takes ALPS's FM percussion 0.3 dB down and 0.75 dB more down from 4 to
  12 kHz; the effect at half rate leaves the level within 0.1 dB at the median and the
  4-12 kHz band 0.2-0.6 dB down (RUBB 2.0).

On the DSi a thread of the ARM9 looks at the events a thousand times a second and sends each
whose frame the two stream channels have reached to calico's sound driver on the ARM7
(`soundPreparePcm`, `soundChSetVolume`, `soundChSetPan`, `soundChSetTimer`, `soundStop`).
calico's ARM7 queues each command word as the FIFO interrupt brings it and its sound thread
acts on it then, not at its 192 Hz tick (`_soundPxiHandler`, `_soundSrvThreadMain` in
`libcalico_ds7.a`), so an event plays within a millisecond of its time. The ARM9 waits rather
than drops when the ARM7's queue is full. 700 to 2100 events a second with the music, up to
2800 with the effects; sending them takes the ARM9 about 8 ms a second. No ARM7 of our own is
needed, and calico's other ARM7 services stay as they are.

### How close

`tests/snd/fast.c --hw 14` plays the events as the DS's channels do (the sample held until the
timer runs out again, volume and pan as the DS's mixer has them) and measures the result against
the exact player; `tests/test_snd_fast.py` holds it, as the DSi plays it (`--fm-half
--effect-half`), over the first 20 s of each song, with and without the effects:

| | ALPS | FORE | MAG | RUBB | SEA | SNOW |
|---|---|---|---|---|---|---|
| Level in 100 ms windows, median, dB | +0.19 | +0.09 | -0.02 | -0.18 | +0.01 | +0.17 |
| ...5th to 95th percentile, dB | -0.42..1.29 | -0.50..1.12 | -0.56..0.26 | -1.35..0.08 | -0.30..0.17 | -0.23..0.87 |
| What the effect adds, dB (exact) | 1.94 (2.19) | 0.26 (0.27) | 0.46 (0.60) | 0.48 (0.60) | 0.13 (0.20) | 0.50 (0.58) |
| Level below 500 Hz, to 4 kHz, to 12 kHz, dB | -0.02, -0.06, +2.07 | -0.01, +0.21, +2.81 | -0.04, -0.36, +2.13 | -0.02, -0.51, -0.70 | +0.01, -0.39, +1.92 | +0.01, +0.11, +2.00 |
| Lag that matches best, samples at 44.1 kHz | 4 | 6 | 4 | 3 | 4 | 4 |

What lies above 4 kHz comes up by about 2 dB: the DS's channels don't interpolate, so a sample
played below the mixer's rate brings its images up with it. Notes keep their times to a tenth of
a millisecond (the fast renderer's lag is 1). Pitch is the timer's: 16756991 Hz over a whole
number, under 5 cents at 44.1 kHz, up to 18 cents at four times that.

### Cost of the hybrid

Milliseconds of ARM9 per second of music, mean and busiest second of 8 s, in the boot check
(32728 Hz), against the fast renderer's:

| | FORE | ALPS | SEA | RUBB | MAG | SNOW |
|---|---|---|---|---|---|---|
| Fast | 381, 451 | 386, 451 | 356, 422 | 295, 372 | 276, 379 | 248, 297 |
| Hybrid | 279, 325 | 268, 325 | 260, 324 | 171, 253 | 186, 291 | 169, 206 |
| Fast with the effects | 626, 983 | 577, 783 | 570, 898 | 541, 890 | 535, 893 | 514, 866 |
| Hybrid with the effects | 507, 881 | 458, 674 | 471, 798 | 445, 801 | 436, 797 | 420, 782 |

Where the hybrid's time goes, for ALPS's song (`snd_fast_profile`, ms a second): the blocks'
bookkeeping (driver, envelopes, slots) 62, the hardware voices' upkeep and sends 44, FM 75 and
bringing it to the output rate 23, the ordinary voices it still mixes 23, the effect 27. FM,
which no DS channel can play, is now the largest part; then the bookkeeping that every slot
needs whoever plays it.

## Checking

`make snd-ref` (`tools/build_snd_ref.sh`) builds the reference, `tools/snd_ref`: `SDDRVS.TSK` on Mednafen's
68000 and SCSP cores (fetched into `build/`, GPL-2, not in this repository), with sound RAM set
up and the driver commanded as the game does it (`snd_init_stage`: sound initial, CD levels, map
change, effect change, mixer change; then the playlist and sequence start). It writes the SCSP's
output and logs every slot register write.

    python3 tools/snd_compare.py ALPS       # one song, in detail
    python3 tools/snd_compare.py --all      # every stage, a line each
    python3 tests/test_snd.py               # also part of make test
    python3 tests/test_snd_fast.py          # the fast renderer against the player; needs no reference

The reference takes driver commands at given samples (`--cmd`), and logs each sequencer
interrupt with the sequences playing and the slot queue. Every check runs twice for each
stage: with the song alone, and with every sound effect of the stage started over it
(`effect_script` in `tools/snd_render.py`). The port's commands are placed by the reference's
sequencer interrupts rather than by time (a start at the step after the one the driver took it
at; a stop where it took it), and so are its pitch passes: the reference's timer runs late on
busy steps, and the two drift apart by more than a step in 20 s.

- **replay** (`tests/snd/replay.c`): the driver's register writes are fed to the player's SCSP,
  whose output must equal the reference's sample for sample, DSP included. A slot that reads
  the driver's work areas while it is set up again (above) can't be followed: the five seconds
  after are counted apart.
- **notes** and **state**: the reference's 68000 is run 8 times as fast as the Saturn's, which
  removes the lateness described under [Timing](#timing). Every key on of the two is paired;
  slots and the twelve slot registers must agree, at key on and every 10 ms after.
- **level**: RMS of each channel alone and of the mix, in 100 ms windows.

The two outputs are not compared sample for sample: notes start a few samples apart in the two
(the 68000 needs time, the player doesn't), which is enough to decorrelate them.
