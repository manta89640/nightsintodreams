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

And the same with every sound effect of the stage played over the song (tools/
snd_render.py effect_script), where the fast renderer's pitch refresh at the start
of each sequencer period moves the phase of the effects' pitch sweeps: there the
level, bands and effect are held as above, and the waveform isn't. A decay can be
an envelope step or two out on a few notes.

And the hybrid the DSi plays (port/common/snd_hw.h): the fast renderer at the DS
mixer's rate with FM at half rate and the effect at half the output rate, handing
its ordinary voices to 14 hardware channels, whose events are played as the DS's
channels play them. Against the exact player, with and without the effects:
  level    in 100 ms windows; the DS's channels don't interpolate, which adds
           what lies above the samples' own rate (the 4-12 kHz band is up to 3 dB up)
  effect   what the effect adds to the level, the voices' sends to it made at an
           eighth of the rate
  timing   the lag at which the two match best, in samples
  voices   no event lost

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
# with sound effects: envelopes that may differ (of the slots' states after each
# period), and by how many steps; the effects alone, which have quiet windows
ENVELOPES = 0.002
ENVELOPE_STEPS = 2
EFFECTS_LEVEL = dict(median=0.15, low=-0.5, high=0.4, worst=6.0, only_one=0)
# with volumes, level offsets and pans: sounds 40 dB down and more, whose last notes
# this ends early, and pans whose filter for the far ear is a plain gain here
VOLUMES_LEVEL = {"mix": dict(median=0.15, low=-0.5, high=0.4, worst=3.5, only_one=0),
                 "effects": dict(median=0.3, low=-6.0, high=1.0, worst=8.0, only_one=10)}
VOLUMES_BANDS = 1.0
HYBRID_VOLUMES_LEVEL = {"mix": dict(median=0.3, low=-1.7, high=2.0, worst=7.0, only_one=0),
                        "effects": dict(median=0.5, low=-7.0, high=3.5, worst=9.0, only_one=10)}
HYBRID_VOLUMES_BANDS = [(-0.3, 0.3), (-0.6, 1.8), (-1.0, 9.0)]
# the hybrid, against the exact player
HYBRID_ARGS = ["--hw", "14", "--fm-half", "--effect-half", "--only-hybrid"]
HYBRID_LEVEL = {"mix": dict(median=0.3, low=-1.5, high=1.5, worst=3.5, only_one=0),
                "dry": dict(median=0.6, low=-1.0, high=2.0, worst=3.5, only_one=0),
                "effects": dict(median=0.2, low=-0.6, high=1.3, worst=5.0, only_one=0)}
HYBRID_EFFECT = 0.3
HYBRID_BANDS = [(-0.2, 0.2), (-0.6, 0.6), (-1.0, 3.2)]     # below 500 Hz, to 4 kHz, to 12 kHz
HYBRID_LAG = 8


SCRIPTS = {"effects": R.effect_script, "volumes": R.mix_script}


def measure(exe: Path, stage: str, effects: str = "", hybrid: bool = False) -> list[list[str]]:
    seq = R.PRS / f"{stage}SEQ.BIN"
    playlist, parts, _ = R.song(stage, R.seq_banks(seq.read_bytes()), None, [0])
    cmds = R.cmd_args(SCRIPTS[effects](stage)) if effects else []
    r = subprocess.run([str(exe), str(R.PRS / f"{stage}SND.BIN"), str(seq), str(R.DRIVER), str(SECONDS), str(RATE),
                        ",".join(map(str, playlist)), *map(hex, parts), *cmds, *(HYBRID_ARGS if hybrid else [])],
                       capture_output=True, text=True)
    if r.returncode != 0:
        return [["failed", r.stderr.strip() or f"exit {r.returncode}"]]
    return [line.split() for line in r.stdout.splitlines()]


def check(stage: str, lines: list[list[str]], effects: str = "") -> list[str]:
    """What is out of bounds, as text."""
    bad, seen = [], set()
    for f in lines:
        what = f[0]
        kind = "mix" if len(f) > 1 and f[1] in ("mix", "dry", "effects") else "channel"
        name = " ".join(f[:2])
        seen.add(what)
        if effects and (what in ("at44", "below8k") or (what in ("level", "bands") and kind == "channel")):
            continue                    # the music's channels are held in the run without effects
        if what == "failed":
            bad.append(" ".join(f))
        elif what == "state":
            cells, registers, envelopes, lfos, keys, steps = (int(x) for x in f[1:7])
            few = effects and envelopes <= cells * ENVELOPES and steps <= ENVELOPE_STEPS
            if registers or lfos or keys or ((envelopes or steps) and not few):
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
            lim = EFFECTS_LEVEL if f[1] == "effects" else LEVEL[kind]
            if effects == "volumes":
                lim = VOLUMES_LEVEL["effects" if f[1] == "effects" else "mix"]
            if (abs(median) > lim["median"] or low < lim["low"] or high > lim["high"] or worst > lim["worst"]
                    or only_one > lim["only_one"]):
                bad.append(f"{name}: median {median}, {low}..{high}, worst {worst}, {only_one:g} windows with one silent")
        elif what == "bands":
            if max(abs(float(x)) for x in f[2:5]) > (VOLUMES_BANDS if effects == "volumes" else BANDS[kind]):
                bad.append(f"{name}: {' '.join(f[2:5])} dB, limit {BANDS[kind]}")
        elif what == "below8k":
            if float(f[2]) < BELOW8K[kind] or f[3] != "1":
                bad.append(f"{name}: {f[2]} dB at lag {f[3]}, limit {BELOW8K[kind]} at lag 1")
    for what in ("state", "echo", "effect", "level", "bands") + (() if effects else ("at44", "below8k")):
        if what not in seen and not bad:
            bad.append(f"no {what} measured")
    return bad


def check_hybrid(lines: list[list[str]], effects: str = "") -> list[str]:
    bad, seen = [], set()
    for f in lines:
        if f[0] == "failed":
            bad.append(" ".join(f))
        if f[0] != "hybrid" or len(f) < 3:
            continue
        what, name = f[1], " ".join(f[:3])
        seen.add(what)
        if what == "level" and f[2] in HYBRID_LEVEL:
            median, low, high, worst, only_one = (float(x) for x in f[3:8])
            lim = HYBRID_LEVEL[f[2]]
            if effects == "volumes":
                lim = HYBRID_VOLUMES_LEVEL["effects" if f[2] == "effects" else "mix"]
            if (abs(median) > lim["median"] or low < lim["low"] or high > lim["high"] or worst > lim["worst"]
                    or only_one > lim["only_one"]):
                bad.append(f"{name}: median {median}, {low}..{high}, worst {worst}, {only_one:g} windows with one silent")
        elif what == "effect":
            if abs(float(f[2]) - float(f[3])) > HYBRID_EFFECT:
                bad.append(f"hybrid effect adds {f[3]} dB, exact {f[2]}")
        elif what == "bands":
            bands = HYBRID_VOLUMES_BANDS if effects == "volumes" else HYBRID_BANDS
            if any(not lo <= float(x) <= hi for x, (lo, hi) in zip(f[3:6], bands)):
                bad.append(f"{name}: {' '.join(f[3:6])} dB, limits {bands}")
        elif what == "below8k":
            if abs(int(f[4])) > HYBRID_LAG:
                bad.append(f"{name}: best at lag {f[4]}, limit {HYBRID_LAG}")
        elif what == "voices":
            if int(f[8]):
                bad.append(f"hybrid: {f[8]} events lost")
    for what in ("level", "effect", "bands", "below8k", "voices"):
        if what not in seen and not bad:
            bad.append(f"no hybrid {what} measured")
    return bad


def summary_hybrid(lines: list[list[str]]) -> str:
    get = lambda *key: next((f for f in lines if tuple(f[:len(key)]) == key), None)
    level, effect, voices, lag = get("hybrid", "level", "mix"), get("hybrid", "effect"), get("hybrid", "voices"), \
        get("hybrid", "below8k", "mix")
    if not (level and effect and voices and lag):
        return "no measurements"
    return (f"level {float(level[3]):+.2f} dB ({level[4]}..{level[5]}), the effect adds {effect[3]} dB "
            f"(exact {effect[2]}), {lag[4]} samples late; {voices[2]} notes on channels, {voices[3]} on one taken, "
            f"{float(voices[11]):.1f} voices a block mixed, {voices[7]} events a second")


def summary(lines: list[list[str]], effects: str = "") -> str:
    get = lambda *key: next((f for f in lines if tuple(f[:len(key)]) == key), None)
    if effects:
        level, alone, state = get("level", "mix"), get("level", "effects"), get("state")
        if not (level and alone and state):
            return "no measurements"
        return (f"at {RATE} Hz the mix's level {float(level[2]):+.2f} dB ({level[3]}..{level[4]}), the effects' "
                f"{float(alone[2]):+.2f} dB ({alone[3]}..{alone[4]}); {state[3]} envelopes of {state[1]} out")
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
        runs = [(s, e, h) for s in stages for h in (False, True) for e in ("", *SCRIPTS)]
        with ThreadPoolExecutor(3) as pool:
            results = list(pool.map(lambda r: measure(exe, *r), runs))
    ok = True
    for (stage, effects, hybrid), lines in zip(runs, results):
        bad = check_hybrid(lines, effects) if hybrid else check(stage, lines, effects)
        ok &= not bad
        name = ("hybrid " if hybrid else "") + (f"{stage} with {effects}" if effects else stage)
        text = summary_hybrid(lines) if hybrid else summary(lines, effects)
        print(f"test_snd_fast: {name}: {'OK' if not bad else 'FAIL'} ({text})")
        for b in bad:
            print(f"    {b}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
