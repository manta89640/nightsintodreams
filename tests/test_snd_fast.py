#!/usr/bin/env python3
"""Holds the fast renderer (port/common/snd_fast.c) to the exact player (port/common/snd.c).

For each stage's song, tests/snd/fast.c plays both and measures them against each
other; this checks its numbers against the limits below. Needs the extracted game
files (skipped without them), not the reference.

  state    after every sequencer period the fast renderer's slot registers, envelopes
           and LFOs are the exact player's, bit for bit
  effect   the stage's effect program was recognised, and adds the same to the level
  at44     at the exact player's rate, the difference between the two lies this far
           below the sound (the mix, and each channel alone)
  level    at the DSi's rate: level in 100 ms windows, fast - exact
  bands    at the DSi's rate: level below 500 Hz, to 4 kHz and to 12 kHz, fast - exact
  below8k  at the DSi's rate, resampled: the difference below 8 kHz against the sound,
           with the fast renderer's one sample of lateness and no more

The limits are what the renderer does with some room; docs/sound.md says where the
differences come from.
"""
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import snd_render as R

SECONDS = 20
RATE = R.FAST_RATE
TONE = {"ALPS", "FORE", "SEA", "SNOW"}      # stages whose effect program has the tone filter

# dB. For a mix and for a channel alone, which can be one instrument's worst case:
# FM lies mostly in what it does to its own noise, so FM channels match least, and
# a channel alone shows the last of a release being faded out, which a mix hides.
AT44 = {"mix": 24, "channel": 8}
LEVEL = {"mix": dict(median=0.15, low=-0.4, high=0.4, worst=1.0, only_one=0),
         "channel": dict(median=1.2, low=-2.0, high=1.0, worst=7.0, only_one=1)}
BANDS = {"mix": 0.4, "channel": 1.8}
BELOW8K = {"mix": 24, "channel": 10}
EFFECT = 0.15


def measure(exe: Path, stage: str) -> list[list[str]]:
    seq = R.PRS / f"{stage}SEQ.BIN"
    playlist, parts, _ = R.song(stage, R.seq_banks(seq.read_bytes()), None, [0])
    r = subprocess.run([str(exe), str(R.PRS / f"{stage}SND.BIN"), str(seq), str(R.DRIVER), str(SECONDS), str(RATE),
                        ",".join(map(str, playlist)), *map(hex, parts)], capture_output=True, text=True)
    if r.returncode != 0:
        return [["failed", r.stderr.strip() or f"exit {r.returncode}"]]
    return [line.split() for line in r.stdout.splitlines()]


def check(stage: str, lines: list[list[str]]) -> list[str]:
    """What is out of bounds, as text."""
    bad, seen = [], set()
    for f in lines:
        what = f[0]
        kind = "mix" if len(f) > 1 and f[1] in ("mix", "dry") else "channel"
        name = " ".join(f[:2])
        seen.add(what)
        if what == "failed":
            bad.append(" ".join(f))
        elif what == "state":
            if any(int(x) for x in f[2:]):
                bad.append(f"state differs: {' '.join(f[2:])} (registers, envelopes, LFOs, keys, largest)")
        elif what == "echo":
            if f[1] != "1" or (f[f.index("tone") + 1] == "1") != (stage in TONE):
                bad.append(f"effect not recognised: {' '.join(f)}")
        elif what == "effect":
            if abs(float(f[1]) - float(f[2])) > EFFECT:
                bad.append(f"effect adds {f[2]} dB, exact {f[1]}")
        elif what == "at44":
            if float(f[2]) < AT44[kind]:
                bad.append(f"{name}: {f[2]} dB, limit {AT44[kind]}")
        elif what == "level":
            median, low, high, worst, only_one = (float(x) for x in f[2:7])
            lim = LEVEL[kind]
            if (abs(median) > lim["median"] or low < lim["low"] or high > lim["high"] or worst > lim["worst"]
                    or only_one > lim["only_one"]):
                bad.append(f"{name}: median {median}, {low}..{high}, worst {worst}, {only_one:g} windows with one silent")
        elif what == "bands":
            if max(abs(float(x)) for x in f[2:5]) > BANDS[kind]:
                bad.append(f"{name}: {' '.join(f[2:5])} dB, limit {BANDS[kind]}")
        elif what == "below8k":
            if float(f[2]) < BELOW8K[kind] or f[3] != "1":
                bad.append(f"{name}: {f[2]} dB at lag {f[3]}, limit {BELOW8K[kind]} at lag 1")
    for what in ("state", "echo", "effect", "at44", "level", "bands", "below8k"):
        if what not in seen and not bad:
            bad.append(f"no {what} measured")
    return bad


def summary(lines: list[list[str]]) -> str:
    get = lambda *key: next((f for f in lines if tuple(f[:len(key)]) == key), None)
    at44, level, below = get("at44", "mix"), get("level", "mix"), get("below8k", "mix")
    channels = [float(f[2]) for f in lines if f[0] == "at44" and f[1].startswith("ch")]
    if not (at44 and level and below and channels):
        return "no measurements"
    return (f"at 44.1 kHz the mix differs {at44[2]} dB down, channels {min(channels):.1f} dB or more; at {RATE} Hz "
            f"level {float(level[2]):+.2f} dB ({level[3]}..{level[4]}), below 8 kHz {below[2]} dB down")


def main() -> int:
    stages = [s for s in sorted(R.STAGES) if (R.PRS / f"{s}SEQ.BIN").exists() and (R.PRS / f"{s}SND.BIN").exists()]
    if not stages or not R.DRIVER.exists():
        print("test_snd_fast: skipped (needs the extracted game files)")
        return 0
    with tempfile.TemporaryDirectory() as t:
        exe = Path(t) / "fast"
        subprocess.run(["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Wno-unused-function", "-I", str(ROOT / "port"),
                        str(ROOT / "tests" / "snd" / "fast.c"), "-lm", "-o", str(exe)], check=True)
        with ThreadPoolExecutor() as pool:
            results = list(pool.map(lambda s: measure(exe, s), stages))
    ok = True
    for stage, lines in zip(stages, results):
        bad = check(stage, lines)
        ok &= not bad
        print(f"test_snd_fast: {stage}: {'OK' if not bad else 'FAIL'} ({summary(lines)})")
        for b in bad:
            print(f"    {b}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
