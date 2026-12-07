# Sound data (`*SND`, `*SEQ`)

The Saturn plays sound on the SCSP under Sega's 68000 sound driver (`SDDRVS.TSK`, a build
tagged `Ver-3.1 NIGHTS`, June 1996). The port doesn't run the driver: `port/common/snd.c` reads
the same data and plays it with its own sequencer and mixer. The sequence and tone bank layouts
follow Sega's standard driver formats as implemented by
[VGMTrans](https://github.com/vgmtrans/vgmtrans) (`src/main/formats/SegSat`). Everything is
big-endian.

## Files

| File | Loaded to | Holds |
|---|---|---|
| `<stage>SND` (`FORESND`, ...) | sound RAM `0xA000` | area map, sound-effect tone banks and sequences, the stage's music tone bank |
| `<stage>SEQ` | LWRAM `0x00200000` | a copy of the area map, then the stage's music: one sequence bank per song variant |
| `SDDRVS.TSK` | sound RAM `0x0000` | the 68000 driver |

The music has many variants per stage (`FORESEQ` 20, `ALPSSEQ` 28, the others 24), back to back
from offset `0x1000`, each a sequence bank holding one song. The area map gives the music five
sequence slots in sound RAM (type 1, id 0); presumably the game copies variants into them as the
Nightopians' mood changes. Which variant goes where, and when, is still to be read from the game
code.

## Area map

8-byte entries from the start of the file, ended by `0xFFFF`:

| Byte | Meaning |
|---|---|
| 0 | high nibble: type (0 tone bank, 1 sequence bank, 2 DSP program, 3 DSP work RAM); low nibble: id |
| 1–3 | sound RAM address |
| 4 | `0x80` (loaded) |
| 5–7 | size |

In every stage, tone banks 1–3 with sequence banks 1–3 are the same common sound effects; tone
bank 0 is the stage's music.

## Tone bank

| Offset | Size | Meaning |
|---|---|---|
| `+0` | u16 | mixer tables (18 bytes each); also the end of the voice table, so voices = (this − 8) / 2 |
| `+2` | u16 | velocity tables (10 bytes each) |
| `+4` | u16 | pitch envelope tables (10 bytes each) |
| `+6` | u16 | pitch LFO tables (4 bytes each) |
| `+8` | u16[] | voice offsets |

A voice is a 4-byte header (bend range in semitones, portamento, layer count − 1, volume bias)
and then 32-byte layers, each covering a key range:

| Offset | Meaning |
|---|---|
| `+0`, `+1` | lowest and highest key |
| `+3` | bit 4: 8-bit PCM (else 16-bit); bits 5–6: loop (0 off, 1 forward, 2 reverse, 3 ping-pong); bits 0–2: sample address bits 16–18 |
| `+4` | sample address bits 0–15, relative to the tone bank |
| `+6`, `+8` | loop start, loop end (samples) |
| `+10` | AR bits 0–4, D1R bits 6–10, D2R bits 11–15 |
| `+12` | RR bits 0–4, DL bits 5–9, KRS bits 10–14 |
| `+15` | total level (0.375 dB a step) |
| `+24` | direct send level (bits 5–7) and pan (bits 0–4) |
| `+25` | unity key: at this key the sample plays at 44.1 kHz |
| `+26` | fine tune (signed, 128 = 50 cents) |
| `+29`–`+31` | velocity, pitch envelope and pitch LFO table numbers |

## Sequence bank

A u16 song count, then u32 song offsets from the bank start. A song:

| Offset | Meaning |
|---|---|
| `+0` | ticks per quarter note (480 in the music) |
| `+2` | tempo event count |
| `+4` | offset of the track (= 8 + 8 × tempo events) |
| `+6` | offset of the first tempo event inside the loop |
| `+8` | tempo events: u32 ticks since the previous one, u32 µs per quarter note |

One track carries all 16 channels. Every event's delta comes before the event takes effect
(the first events of each song confirm it: the program changes only line up that way).

| Event | Bytes | Meaning |
|---|---|---|
| `00`–`7F` | st key vel gate delta | note on, channel = st & 15; st bit 6 is gate bit 8, bit 5 is delta bit 8 |
| `Bx` | ctl val delta | controller; val bit 7 is delta bit 8. 7 volume, 10 pan, 11 expression, 32 tone bank |
| `Cx` | prog delta | program (voice in the channel's tone bank) |
| `Dx` | x delta | channel pressure (ignored) |
| `Ex` | val delta | pitch bend, (val << 7) − 8192 |
| `81` | u16 target, count | call: play `count` events at track + target, then return |
| `82` | delta | first one marks the loop start; the second jumps back to it |
| `83` | | end of track |
| `87`–`8B` | | add 256, 512, 2048, 4096, 8192 to the next note's gate |
| `8C`–`8F` | | rest 256, 512, 2048, 4096 ticks |

All 144 music variants play through without an unknown event.

## Pitch, as the driver computes it

From `SDDRVS.TSK` `0x1486`–`0x14EE`, run for each slot:

1. `pitch` = the channel's bend (8.8 semitones, set by `0x35xx` from the bend value and the
   voice's bend range) + the layer's fine tune (byte +26, in 1/256 semitone).
2. `index` = ((`pitch` >> 8) + key + 96 − unity key) & 255.
3. The byte at `0x3FE4 + index` gives OCT (high nibble, signed) and the note (low nibble).
   Indexes 0–191 cover −8 to +7 octaves around the unity key. Past +95 semitones the driver
   reads on into unrelated data, and some FM modulators depend on that: their unity key is 0, so
   melody notes land there, back near octave 0. Doing the arithmetic properly instead puts them
   8 octaves too high.
4. FNS = the byte at `0x40A4 + ((note << 8 | (pitch & 0xFF)) & 0xFFE) / 2`, plus 256 for each of
   the thresholds 495, 899 and 1241 it reaches (the table is 1024 × (2^(n/12) − 1)).
5. The slot steps 2^OCT × (1024 + FNS) / 1024 samples per output sample, at 44.1 kHz.

So the port reads both tables from the user's `SDDRVS.TSK` (`snd_driver`).

## FM and the LFO

The driver copies layer bytes +16–17 into the slot's MDL/MDXSL/MDYSL register as they are
(`SDDRVS.TSK` `0x3846`–`0x3858`), byte +14 into STWINH/SDIR, and bytes +20–21 into the LFO
register (`0x386E`–`0x387C`). Byte +2 bit 5 isn't FM: it makes the driver derive the total level
from the velocity table (`0x38BC`, `0x38EC`).

The SCSP keeps a stack of the last 64 slot outputs (two samples of 32 slots). A slot with a
modulation level adds the average of two stack entries, picked by MDXSL and MDYSL relative to its
own position, to its sample read position: `(x << 10) >> (26 − MDL)` samples, doubled for
16-bit samples (MAME's SCSP). Offset 0 is the slot's own output from two samples back, and
that is what the music's FM voices use: self-feedback, turning simple waveforms into square-
and saw-like tones. The muted first layers of those voices don't feed the others.

The LFO register gives a frequency (LFOF, 0.17–172 Hz), a waveform each for pitch and amplitude
(saw, square, triangle, noise) and depths (PLFOS up to 494 cents, ALFOS up to 24 dB). Several
held-note instruments use it for vibrato.

## Voices

The driver retriggers the slot already playing a note's channel and key instead of taking a
new one (`0x36EC`–`0x371E`). Without that, fast arpeggios fill all 32 slots with fading notes
and every new note cuts another off. With it, ALPS and FORE stay within 32 slots; denser songs
still need to cut notes, and the driver's own choice of which (it walks a slot table round-robin
from `0x36E0`) is not ported yet: the player cuts released notes first, quietest first.

Envelope rates follow MAME's SCSP, including key rate scaling: unless KRS is 15, each rate gets
octave + 2 × KRS + FNS bit 9 added, so higher notes run their envelopes faster.

## The port's player

`port/common/snd.c` mixes up to 32 voices (the SCSP's slots) at 44.1 kHz, a sample at a time
with modulators before their carriers: 8- and 16-bit PCM with loops and linear interpolation,
the driver's pitch computation, FM through the slot stack, the LFO, an AR/D1R/
D2R/RR envelope with MAME's SCSP rate tables, total level, direct send level and pan, and channel
volume, expression and pan. Not modelled yet: velocity tables, pitch envelopes, the driver's own pitch
LFO tables, key rate scaling, reverse and ping-pong loops, mixer tables and the DSP (reverb). The envelope and level
curves are approximations, to be checked by ear and against MAME.

`python3 tools/snd_render.py FORE 0 --seconds 60` renders a song to `build/sound/FORE_00.wav`
through the same C (`--list` lists the variants).
