#!/usr/bin/env python3
"""Render a stage's music with the port's sound player (port/common/snd.c) to WAV.

    python3 tools/snd_render.py ALPS [--seconds 120]       # the song, as the game plays it
    python3 tools/snd_render.py ALPS --variant 2           # with another variant of every part
    python3 tools/snd_render.py ALPS --variant 0,3,1,0,2,2,1   # or a variant for each part
    python3 tools/snd_render.py ALPS 5                     # one sequence of ALPSSEQ, looped alone
    python3 tools/snd_render.py ALPS --list                # the sequences: part and variant
    python3 tools/snd_render.py ALPS --stems               # one WAV per channel/instrument
    python3 tools/snd_render.py ALPS --dry                 # without the effect DSP (reverb)
    python3 tools/snd_render.py ALPS --fast                # with the fast renderer, as the DSi plays it
    python3 tools/snd_render.py ALPS --fast --rate 22050   # the fast renderer at another rate
    python3 tools/snd_render.py ALPS --reference           # by the real driver instead (make snd-ref)
    python3 tools/snd_render.py ALPS --effects             # every sound effect of the stage over the music
    python3 tools/snd_render.py ALPS --effects-only        # the same, without the music

Stage names are the file stems: ALPS, FORE, MAG, RUBB, SEA, SNOW. The music's tone
bank is in <stem>SND, its sequences in <stem>SEQ: a song is a playlist of parts, and
every part has four variants, which the game draws between as the stage's mood
changes (docs/sound.md).
"""
import argparse
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PRS = ROOT / "extracted" / "usa" / "prs"
DRIVER = ROOT / "extracted" / "usa" / "files" / "SDDRVS.TSK"
OUT = ROOT / "build" / "sound"
EXE = ROOT / "build" / "host" / "snd_render"
REF = ROOT / "build" / "snd_ref" / "snd_ref"
SOURCES = [ROOT / "tools" / "snd_render.c", ROOT / "port" / "common" / "snd.c", ROOT / "port" / "common" / "snd_fast.c",
           ROOT / "port" / "common" / "snd_hw.c"]
FAST_RATE = 32728      # the DS mixer's rate, which the DSi build renders at
SEQ_PERIOD = 88        # samples between the driver's sequencer steps

# Per stage, from the game: the playlist it writes to sound RAM 0x7C0 before starting
# sequence 0 (func_06032608 and the functions after it), and which of a part's four
# sequences each variant number selects (snd_variant_order_table).
STAGES = {
    "ALPS": ([0, 1, 2, 3, 4, 5, 6, 0x80, 0, 0xFF], [0, 3, 1, 2]),
    "SNOW": ([0, 1, 2, 3, 4, 5, 0x80, 0, 0xFF], [0, 1, 3, 2]),
    "FORE": ([0, 1, 2, 3, 4, 0x80, 0, 0xFF], [0, 1, 2, 3]),
    "SEA": ([0, 1, 2, 3, 4, 5, 0x80, 1, 0xFF], [0, 2, 1, 3]),
    "RUBB": ([0, 1, 2, 3, 4, 5, 0x80, 0, 0xFF], [0, 1, 3, 2]),
    "MAG": ([0, 1, 2, 3, 4, 5, 0x80, 0, 0xFF], [0, 3, 2, 1]),
}
LOOP_ONE = [0, 0x80, 0, 0xFF]
EFFECT_BANKS = (1, 2, 3)   # the *SND sequence banks of the sound effects (docs/sound.md)


def effect_songs(stage: str) -> list[tuple[int, int]]:
    """(bank, song) of every sound effect in <stage>SND, from its area map."""
    d = (PRS / f"{stage}SND.BIN").read_bytes()
    found, seen = [], set()
    for p in range(0, len(d) - 8, 8):
        if d[p] == 0xFF:
            break
        bank, addr = d[p] & 15, struct.unpack_from(">I", d, p)[0] & 0xFFFFF
        if d[p] >> 4 == 1 and bank in EFFECT_BANKS and bank not in seen and 0xA000 <= addr < 0xA000 + len(d):
            seen.add(bank)
            found += [(bank, song) for song in range(struct.unpack_from(">H", d, addr - 0xA000)[0])]
    return sorted(found)


def effect_script(stage: str) -> list[tuple[int, list[int]]]:
    """Driver commands that play every sound effect of a stage over its music, as
    (sample, [command, parameters...]): one each 150 ms from 1 s on, each on the next
    of control numbers 1-7 in turn, which stops what that number was playing, and
    every fourth stopped 70 ms in. The DSi's boot check plays the same
    (snd_stage_effect_script)."""
    cmds = []
    for i, (bank, song) in enumerate(effect_songs(stage)):
        at, ctl = 44100 + 6615 * i, 1 + i % 7
        cmds.append((at, [1, ctl, bank, song]))
        if i % 4 == 3:
            cmds.append((at + 3087, [2, ctl]))
    return sorted(cmds, key=lambda c: c[0])


def link_script(stage: str) -> list[tuple[int, list[int]]]:
    """The commands of a long link, as the game sends them (func_0601A2BC): each ring,
    half star ring, chip and star higher than the last on number 5, with a pan. No song
    follows itself: snd_compare.py knows a start by its song."""
    higher, pan = [0, 4, 2, 7, 4, 11, 7, 14, 11, 19], [0x0B, 0x13]
    cmds = []
    for i in range(48):
        at, song = 44100 + 8820 * i, (17, 13, 15, 14)[i % 4]
        cmds += [(at, [0x17, 5, higher[min(i % 12, 9)]]), (at, [0x0E, 5, 0x80 | pan[i & 1]]), (at, [1, 5, 1, song])]
    return cmds


def mix_script(stage: str) -> list[tuple[int, list[int]]]:
    """Volumes, levels and pans, as the game sends them: the DSP inputs' pans going round
    and a level coming and going as with a sound that passes the player (snd_play_positional),
    effects under them on numbers 1-7, a number's volume, and the music's fade at the end
    of a dream (snd_bgm_fade_out) with its fade in."""
    cmds = []
    # what the game plays so: they send to the panned inputs
    songs = [(1, 10), (1, 56), (1, 60)] + [s for s in effect_songs(stage) if s[0] == 3]
    for i in range(140):
        at = 44100 + 5145 * i
        if i % 4 == 0:
            bank, song = songs[i // 4 % len(songs)]
            cmds.append((at, [1, 1 + i // 4 % 7, bank, song]))
        ctl = 1 + (i // 4 - i % 2) % 7
        cmds.append((at + 1470, [0x18, ctl, (-128 + abs(127 - i * 9 % 254)) & 0xFF]))
        cmds.append((at + 2940, [0x11, *(0x80 | (i + 8 * v) % 31 for v in range(4))]))
    cmds += [(44100 * 6, [5, 0, 1, 16]), (44100 * 10, [5, 0, 127, 16]), (44100 * 13, [5, 3, 80, 0]),
             (44100 * 14, [5, 0, 60, 7]), (44100 * 15, [5, 0, 100, 0])]
    return sorted(cmds, key=lambda c: c[0])


def cmd_args(cmds, rate: int = 44100) -> list[str]:
    """--cmd options for tools/snd_render.c and tools/snd_ref, times converted to `rate`."""
    out = []
    for at, c in cmds:
        out += ["--cmd", f"{at * rate // 44100}:" + ",".join(map(str, c))]
    return out


def seq_banks(data: bytes) -> list[int]:
    """Offsets of the one-song sequence banks after the area map: four per part."""
    found = []
    for o in range(0x1000, len(data) - 16, 2):
        if struct.unpack_from(">H", data, o)[0] != 1 or struct.unpack_from(">I", data, o + 2)[0] != 6:
            continue
        ppqn, ntempo, track, loop = struct.unpack_from(">4H", data, o + 6)
        if 8 + ntempo * 8 == track and loop < track and 24 <= ppqn <= 960:
            found.append(o)
    return found


def song_programs(data: bytes, bank: int) -> dict[int, set[int]]:
    """Channel -> the programs its notes use, from a walk of the sequence's track."""
    base = bank + 6
    track = base + struct.unpack_from(">H", data, base + 4)[0]
    p, prog, used = track, [0] * 16, {}
    while p < len(data):
        st = data[p]
        if st < 0x80:
            used.setdefault(st & 15, set()).add(prog[st & 15])
            p += 5
        elif st & 0xF0 == 0xB0:
            p += 4
        elif st & 0xF0 == 0xC0:
            prog[st & 15] = data[p + 1] & 0x7F
            p += 3
        elif st & 0xF0 >= 0xD0:
            p += 3
        elif st == 0x81:
            p += 4
        elif st == 0x82:
            p += 2
        elif st == 0x83:
            break
        else:
            p += 1
    return used


def song(stage: str, banks: list[int], one: int | None, variants: list[int]) -> tuple[list[int], list[int], str]:
    """The playlist, the sequence bank of each part, and a name for the output."""
    if one is not None:
        return LOOP_ONE, [banks[one]], f"{stage}_{one:02}"
    playlist, order = STAGES[stage]
    nparts = len(banks) // 4
    if len(variants) == 1:
        variants = variants * nparts
    if len(variants) != nparts or not all(0 <= v < 4 for v in variants):
        raise ValueError(f"{stage} has {nparts} parts, each with variants 0-3")
    parts = [banks[part * 4 + order[v]] for part, v in enumerate(variants)]
    return playlist, parts, stage if not any(variants) else f"{stage}_v{''.join(map(str, variants))}"


def build() -> None:
    headers = list((ROOT / "port" / "common").glob("*.h"))
    if EXE.exists() and all(EXE.stat().st_mtime > p.stat().st_mtime for p in SOURCES + headers):
        return
    EXE.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-I", str(ROOT / "port"),
                    *map(str, SOURCES), "-lm", "-o", str(EXE)], check=True)


def render(stage: str, playlist: list[int], parts: list[int], out: Path, seconds: float, *extra: str,
           quiet: bool = False) -> int:
    build()
    out.parent.mkdir(parents=True, exist_ok=True)
    return subprocess.run([str(EXE), str(PRS / f"{stage}SND.BIN"), str(PRS / f"{stage}SEQ.BIN"), str(DRIVER),
                           str(out), str(seconds), ",".join(map(str, playlist)), *map(hex, parts), *extra],
                          stdout=subprocess.DEVNULL if quiet else None).returncode


def render_reference(stage: str, playlist: list[int], parts: list[int], out: Path, seconds: float,
                     channel: int | None, dry: bool, cmds=(), effects_only: bool = False) -> int:
    """The same through tools/snd_ref: SDDRVS.TSK on an emulated 68000 and SCSP, at the Saturn's speed."""
    if not REF.exists():
        print("snd_render: build the reference first: make snd-ref", file=sys.stderr)
        return 2
    out.parent.mkdir(parents=True, exist_ok=True)
    cmd = [str(REF), str(DRIVER), str(PRS / f"{stage}SND.BIN")]
    for off in parts:
        cmd += ["--seq", f"{PRS / (stage + 'SEQ.BIN')}:{off}"]
    cmd += ["--chain", ",".join(map(str, playlist)), "--seconds", str(seconds), "--wav", str(out)]
    cmd += ["--solo", str(channel)] if channel is not None else []
    cmd += ["--dry"] if dry else []
    cmd += cmd_args(cmds) + (["--effects-only"] if effects_only else [])
    code = subprocess.run(cmd).returncode
    if code == 0:
        print(out)
    return code


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("stage", choices=sorted(STAGES))
    ap.add_argument("sequence", nargs="?", type=int, help="play only this sequence of the SEQ file, looped")
    ap.add_argument("--variant", default="0", help="variant (0-3) of every part, or one per part: 0,3,1,...")
    ap.add_argument("--seconds", type=float, default=120)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--channel", type=int, help="render only this channel (0-15)")
    ap.add_argument("--stems", action="store_true",
                    help="one WAV per channel with notes, named after its instrument (program)")
    ap.add_argument("--dry", action="store_true", help="leave out the effect DSP")
    ap.add_argument("--fast", action="store_true",
                    help="render with the fast renderer (port/common/snd_fast.c) instead of the exact player")
    ap.add_argument("--rate", type=int, default=FAST_RATE, help=f"output rate of --fast (default {FAST_RATE})")
    ap.add_argument("--reference", action="store_true",
                    help="render with the real driver on the reference (tools/snd_ref) instead of the port's player")
    ap.add_argument("--effects", action="store_true",
                    help="play every sound effect of the stage over the music, one every 150 ms")
    ap.add_argument("--effects-only", action="store_true", help="the same, without the music in the mix")
    a = ap.parse_args()

    snd, seq = PRS / f"{a.stage}SND.BIN", PRS / f"{a.stage}SEQ.BIN"
    if not snd.exists() or not seq.exists():
        print(f"snd_render: need {snd.name} and {seq.name} in {PRS}", file=sys.stderr)
        return 2
    data = seq.read_bytes()
    banks = seq_banks(data)
    if a.list:
        order = STAGES[a.stage][1]
        for i, o in enumerate(banks):
            print(f"{i:2}  0x{o:05X}  part {i // 4}, variant {order.index(i % 4)}")
        return 0
    if a.sequence is not None and not 0 <= a.sequence < len(banks):
        print(f"snd_render: {seq.name} has sequences 0-{len(banks) - 1}", file=sys.stderr)
        return 2
    try:
        playlist, parts, name = song(a.stage, banks, a.sequence, [int(v) for v in a.variant.split(",")])
    except ValueError as e:
        print(f"snd_render: {e}", file=sys.stderr)
        return 2
    extra = ["--dry"] if a.dry else []
    if a.dry:
        name += "_dry"
    cmds = effect_script(a.stage) if a.effects or a.effects_only else []
    if cmds:
        name += "_sfx" if a.effects else "_sfxonly"
    if a.fast:
        if a.reference:
            print("snd_render: --fast or --reference", file=sys.stderr)
            return 2
        extra += ["--fast", str(a.rate)]
        name += "_fast" if a.rate == FAST_RATE else f"_fast{a.rate}"
    extra += cmd_args(cmds, a.rate if a.fast else 44100) + (["--effects-only"] if a.effects_only else [])
    if a.reference:
        if a.stems:
            print("snd_render: --reference renders the mix or one --channel", file=sys.stderr)
            return 2
        name += "_ref" if a.channel is None else f"_ref_ch{a.channel:02}"
        return render_reference(a.stage, playlist, parts, OUT / f"{name}.wav", a.seconds, a.channel, a.dry,
                                cmds, a.effects_only)
    if a.stems:
        used: dict[int, set[int]] = {}
        for bank in parts:
            for ch, progs in song_programs(data, bank).items():
                used.setdefault(ch, set()).update(progs)
        for ch, progs in sorted(used.items()):
            stem = "+".join(f"prog{p:02}" for p in sorted(progs))
            render(a.stage, playlist, parts, OUT / f"{name}_ch{ch:02}_{stem}.wav", a.seconds, "--channel", str(ch), *extra)
        return 0
    if a.channel is not None:
        return render(a.stage, playlist, parts, OUT / f"{name}_ch{a.channel:02}.wav", a.seconds,
                      "--channel", str(a.channel), *extra)
    return render(a.stage, playlist, parts, OUT / f"{name}.wav", a.seconds, *extra)


if __name__ == "__main__":
    sys.exit(main())
