#!/usr/bin/env python3
"""Render a stage's music with the port's sound player (port/common/snd.c) to WAV.

    python3 tools/snd_render.py FORE [song] [--seconds 60]     # build/sound/FORE_00.wav
    python3 tools/snd_render.py FORE --list                    # the songs in FORESEQ

Stage names are the file stems: ALPS, FORE, MAG, RUBB, SEA, SNOW. The music's tone
bank is in <stem>SND, its songs in <stem>SEQ: after a copy of the area map, one
sequence bank per song variant.
"""
import argparse
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PRS = ROOT / "extracted" / "usa" / "prs"
OUT = ROOT / "build" / "sound"
EXE = ROOT / "build" / "host" / "snd_render"
SOURCES = [ROOT / "tools" / "snd_render.c", ROOT / "port" / "common" / "snd.c"]


def seq_banks(data: bytes) -> list[int]:
    """Offsets of the one-song sequence banks after the area map."""
    found = []
    for o in range(0x1000, len(data) - 16, 2):
        if struct.unpack_from(">H", data, o)[0] != 1 or struct.unpack_from(">I", data, o + 2)[0] != 6:
            continue
        ppqn, ntempo, track, loop = struct.unpack_from(">4H", data, o + 6)
        if 8 + ntempo * 8 == track and loop < track and 24 <= ppqn <= 960:
            found.append(o)
    return found


def build() -> None:
    headers = list((ROOT / "port" / "common").glob("*.h"))
    if EXE.exists() and all(EXE.stat().st_mtime > p.stat().st_mtime for p in SOURCES + headers):
        return
    EXE.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-I", str(ROOT / "port"),
                    *map(str, SOURCES), "-lm", "-o", str(EXE)], check=True)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("stage")
    ap.add_argument("song", nargs="?", type=int, default=0)
    ap.add_argument("--seconds", type=float, default=60)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--channel", type=int, help="render only this MIDI-style channel (0-15)")
    a = ap.parse_args()

    snd, seq = PRS / f"{a.stage}SND.BIN", PRS / f"{a.stage}SEQ.BIN"
    if not snd.exists() or not seq.exists():
        print(f"snd_render: need {snd.name} and {seq.name} in {PRS}", file=sys.stderr)
        return 2
    banks = seq_banks(seq.read_bytes())
    if a.list:
        for i, o in enumerate(banks):
            print(f"{i:2}  0x{o:05X}")
        return 0
    if not 0 <= a.song < len(banks):
        print(f"snd_render: {seq.name} has songs 0-{len(banks) - 1}", file=sys.stderr)
        return 2
    build()
    OUT.mkdir(parents=True, exist_ok=True)
    out = OUT / (f"{a.stage}_{a.song:02}.wav" if a.channel is None else f"{a.stage}_{a.song:02}_ch{a.channel:02}.wav")
    driver = ROOT / "extracted" / "usa" / "files" / "SDDRVS.TSK"
    return subprocess.run([str(EXE), str(snd), str(seq), hex(banks[a.song]), "0", str(a.seconds),
                           str(out), str(driver)] + ([hex(1 << a.channel)] if a.channel is not None else [])).returncode


if __name__ == "__main__":
    sys.exit(main())
