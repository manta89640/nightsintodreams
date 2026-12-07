# Sound data (`*SND`, `*SEQ`) and the music player

The Saturn plays sound on the SCSP under Sega's 68000 sound driver (`SDDRVS.TSK`, a build
tagged `Ver-3.1 NIGHTS`, June 1996). The port doesn't run the driver: `port/common/snd.c` is a
port of the driver's music logic on a software model of the SCSP. Both halves are checked
against the real driver running on an emulated 68000 and SCSP ([Checking](#checking)).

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

In every stage, tone banks 1–3 with sequence banks 1–3 are the same common sound effects; tone
bank 0 is the stage's music, DSP program 0 its reverb.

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

Only the music is played (sequence control number 0). Sound effects are ordinary sequences on
the other control numbers and would run on the same slots.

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

So as it stands this is the reference player for the port, not something the DSi can run: there
the slots would have to go to the console's own sound channels where they can, and the reverb
be something cheaper than the SCSP's program.

## Checking

`make snd-ref` (`tools/build_snd_ref.sh`) builds the reference, `tools/snd_ref`: `SDDRVS.TSK` on Mednafen's
68000 and SCSP cores (fetched into `build/`, GPL-2, not in this repository), with sound RAM set
up and the driver commanded as the game does it (`snd_init_stage`: sound initial, CD levels, map
change, effect change, mixer change; then the playlist and sequence start). It writes the SCSP's
output and logs every slot register write.

    python3 tools/snd_compare.py ALPS       # one song, in detail
    python3 tools/snd_compare.py --all      # every stage, a line each
    python3 tests/test_snd.py               # also part of make test

- **replay** (`tests/snd/replay.c`): the driver's register writes are fed to the player's SCSP,
  whose output must equal the reference's sample for sample, DSP included.
- **notes** and **state**: the reference's 68000 is run 8 times as fast as the Saturn's, which
  removes the lateness described under [Timing](#timing). Every key on of the two is paired;
  slots and the twelve slot registers must agree, at key on and every 10 ms after.
- **level**: RMS of each channel alone and of the mix, in 100 ms windows.

The two outputs are not compared sample for sample: notes start a few samples apart in the two
(the 68000 needs time, the player doesn't), which is enough to decorrelate them.
