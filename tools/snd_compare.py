#!/usr/bin/env python3
"""Compare the port's sound player with the real driver on an emulated SCSP.

    sh tools/build_snd_ref.sh                              # once: builds the reference
    python3 tools/snd_compare.py ALPS [--seconds 60]       # the song
    python3 tools/snd_compare.py ALPS 5                    # one sequence, looped alone
    python3 tools/snd_compare.py --all                     # every stage's song, one line each

The reference (tools/snd_ref) runs SDDRVS.TSK on a 68000 and SCSP core, set up and
commanded as the game does it, with its 68000 sped up so that it isn't late with
its notes (docs/sound.md); the port (port/common/snd.c) is rendered through
tools/snd_render. Three comparisons:

  notes   every key on of the two, paired per channel and key in order: the time
          between them, the twelve slot registers the driver had set at that
          moment, and how long the note was held
  state   every slot's registers and whether it is keyed on, every 10 ms: where the
          two disagree in three snapshots running (less is the reference's 68000
          being a few samples behind at a note's start and end). For this the
          port refreshes its pitches when the reference does.
  level   RMS over 100 ms windows of each channel on its own, without the effect
          DSP, and of the whole mix with it

The two outputs are not compared sample for sample: the notes of the two start a
few samples apart, which is enough to make that meaningless. tests/test_snd.py
does it properly, by replaying the reference's register writes into the port.

Options and stage names are those of tools/snd_render.py.
"""
import argparse
import array
import bisect
import math
import re
import subprocess
import sys
import wave
from collections import Counter, defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import snd_render as R

REF = R.ROOT / "build" / "snd_ref" / "snd_ref"
OUT = R.OUT / "compare"
WINDOW = 4410
FAST = 8        # 68000 speed-up for the comparisons that are about what the driver computes
REGS = ["SA hi/loop", "SA", "LSA", "LEA", "AR/D1R/D2R", "RR/DL/KRS", "TL", "FM", "pitch", "LFO", "DSP send", "pan/level"]
# bits of each register that are the driver's to set at key on (EFSDL/EFPAN of
# register 11 belong to the mixer, not to the note)
MASK = [0x0FFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0x0FFF, 0xFFFF, 0xFFFF, 0xFFFF, 0x00FF, 0xFF00]


SNAP = 441


def run_ref(stage, playlist, parts, seconds, wav, log=None, solo=None, dry=False, speed=None, ram=None, cmds=(),
            effects_only=False):
    seq = R.PRS / f"{stage}SEQ.BIN"
    cmd = [str(REF), str(R.DRIVER), str(R.PRS / f"{stage}SND.BIN")]
    for off in parts:
        cmd += ["--seq", f"{seq}:{off}"]
    cmd += ["--chain", ",".join(map(str, playlist)), "--seconds", str(seconds), "--cpu-speed", str(speed or FAST)]
    if wav:
        cmd += ["--wav", str(wav)]
    if log:
        cmd += ["--log", str(log), "--snap", str(SNAP), "--timers"]
    if ram:
        cmd += ["--ram", str(ram)]
    if solo is not None:
        cmd += ["--solo", str(solo)]
    if dry:
        cmd += ["--dry"]
    cmd += R.cmd_args(cmds) + (["--effects-only"] if effects_only else [])
    subprocess.run(cmd, check=True)


def notes(path):
    """Key ons as [time, slot, ch, key, vel, layer, regs, off time, time of the slot's next key on, sequence]."""
    out, sounding, last = [], {}, {}
    for line in open(path):
        f = line.split()
        if len(f) < 3:
            continue
        t = int(f[0])
        if f[1] == "on":
            kv = dict(x.split("=") for x in f[2:])
            n = [t, int(kv["slot"]), int(kv["ch"]), int(kv["key"]), int(kv["vel"]), int(kv["layer"], 16),
                 [int(x, 16) for x in kv["regs"].split(",")], None, None, int(kv["seq"])]
            if n[1] in last:
                last[n[1]][8] = t
            sounding[n[1]] = last[n[1]] = n
            out.append(n)
        elif f[1] == "off":
            slot = int(f[2].split("=")[1])
            if slot in sounding:
                sounding.pop(slot)[7] = t
    return out


class Steps:
    """The reference's sequencer interrupts, and the port's sequencer steps they are.

    Both count their steps from the one that plays the music's first note. The port's
    come every 88 samples; the reference's timer runs late on busy steps, so the two
    drift apart, by more than a step in 20 s: events between steps are placed by the
    step they follow."""

    def __init__(self, ref_log, port_log):
        self.isr, self.sent, self.passes, first = [], [], [], None
        for line in open(ref_log):
            f = line.split()
            if len(f) > 2 and f[1] == "seqs":           # the sequencer interrupt starting
                self.isr.append((int(f[0]), f[2:]))
            elif len(f) > 3 and f[1] == "cmd":
                self.sent.append((int(f[0]), int(f[3])))
            elif len(f) > 2 and f[1] == "common" and f[2] == "a=418":  # timer A restarted, just before a pitch pass
                self.passes.append(int(f[0]))
            elif first is None and len(f) > 3 and f[1] == "on" and f[3] == "seq=0":
                first = int(f[0])
        port_first = next(n[0] for n in notes(port_log) if n[9] == 0)
        self.i0 = max(i for i, (t, _) in enumerate(self.isr) if t <= first)
        self.k0 = (port_first + 1) // R.SEQ_PERIOD
        self.times = [t for t, _ in self.isr]

    def port_step(self, i):
        """The sample the port runs the step of the reference's interrupt i on."""
        return R.SEQ_PERIOD * (self.k0 + i - self.i0) - 1

    def port_time(self, t):
        i = bisect.bisect_right(self.times, t) - 1
        return self.port_step(i) + (t - self.times[i]) if i >= 0 else 0

    def cmds(self, cmds):
        """The commands for the port, each just before the step of the reference's first
        interrupt to find it done: its sequence started or stopped."""
        out = []
        for (_, c), (t, ctl) in zip(cmds, self.sent):
            after = range(bisect.bisect_left(self.times, t), len(self.isr))
            # started: playing another song than before (not that one ending); stopped: not
            # playing. A stop of a number that isn't playing changes nothing: the next interrupt
            if c[0] > 2:        # it shows in the next notes only: before the start that follows it
                out.append((self.port_step(after[0]) - R.SEQ_PERIOD // 2, c))
                continue
            before = self.isr[after[0] - 1][1][ctl] if after and after[0] else None
            done = (lambda st: st[0] == "1" and st != before) if c[0] == 1 else (lambda st: st[0] == "0")
            i = next((i for i in after[:50] if done(self.isr[i][1][ctl])), after[0])
            # a start plays at that step; a stop lets its notes go as the driver takes it
            out.append((self.port_step(i) - R.SEQ_PERIOD // 2 if c[0] == 1 else self.port_time(t), c))
        return out


def port_notes(stage, playlist, parts, seconds, ref_log, wav, log, cmds=()):
    """Renders the port (without the effect) with its trace; returns the reference's and the port's notes.

    The driver refreshes pitches off a timer whose periods it partly loses (docs/sound.md),
    so the port is rendered twice: once to find where its steps fall against the
    reference's, then with its pitch passes and its sound effect commands placed as the
    reference's are."""
    ref = notes(ref_log)
    R.render(stage, playlist, parts, wav, seconds, "--dry", "--trace", str(log), quiet=True)
    steps = Steps(ref_log, log)
    passes = Path(str(log) + ".passes")
    with open(passes, "w") as f:
        for t in steps.passes:
            f.write(f"{max(0, steps.port_time(t))}\n")
    R.render(stage, playlist, parts, wav, seconds, "--dry", "--trace", str(log), "--snap", str(SNAP),
             "--passes", str(passes), *R.cmd_args(steps.cmds(cmds) if cmds else ()), quiet=True)
    return ref, notes(log)


def snaps(path):
    """time -> per slot (keyed on, registers)."""
    out = {}
    for line in open(path):
        f = line.split()
        if len(f) > 2 and f[1] == "snap":
            out[int(f[0])] = [(c[0] != "3", [int(x, 16) for x in c.split(",")[1:]]) for c in f[2:]]
    return out


def pitch_cents(reg):
    octave = (reg >> 11 & 15) - (16 if reg & 0x4000 else 0)
    return 1200 * (octave + math.log2((1024 + (reg & 0x3FF)) / 1024))


def compare_state(ref, port, verbose):
    """Counts slot state cells (key state and 12 registers, per slot and snapshot) that differ in three or more snapshots running."""
    times = sorted(t for t in ref if t in port and t >= 44100)      # the reference sets its mixer up in the first second
    run, runs, cells, bad = defaultdict(int), Counter(), 0, 0
    examples, cents = {}, []
    for t in times:
        for n in range(32):
            (ron, rr), (pon, pr) = ref[t][n], port[t][n]
            diffs = [-1] if ron != pon else []
            # slots 16 and 17 return the CD's audio, which the port has none of
            diffs += [i for i in range(12) if (rr[i] ^ pr[i]) & (0xFFFF if i == 11 and n < 16 else MASK[i])]
            cells += 13
            for i in range(-1, 12):
                if i in diffs:
                    run[(n, i)] += 1
                    if run[(n, i)] == 3:
                        runs[i] += 1
                        examples.setdefault(i, (t, n, rr[i] if i >= 0 else ron, pr[i] if i >= 0 else pon))
                    if run[(n, i)] >= 3:
                        bad += 1 + 2 * (run[(n, i)] == 3)
                        if i == 8:
                            cents.append(abs(pitch_cents(rr[8]) - pitch_cents(pr[8])))
                else:
                    run[(n, i)] = 0
    if verbose:
        print(f"state   {len(times)} snapshots: {cells - bad} of {cells} slot state cells equal, or different for under 30 ms")
        for i, c in sorted(runs.items()):
            t, n, rv, pv = examples[i]
            what = "key state" if i < 0 else f"register {i} ({REGS[i]})"
            show = f"reference {rv}, port {pv}" if i < 0 else f"reference {rv:04x}, port {pv:04x}"
            print(f"        {what}: {c} times for longer, e.g. slot {n} at {t}: {show}")
        if cents:
            cents.sort()
            print(f"        the pitch differences are {pct(cents, 0.5):.1f} cents at the median, {cents[-1]:.1f} at most")
    return {"cells": cells, "bad": bad, "runs": sum(runs.values()), "by_reg": dict(runs), "cents": max(cents, default=0)}


def samples(path):
    w = wave.open(str(path))
    return array.array("h", w.readframes(w.getnframes()))


def rms(a):
    return [math.sqrt(sum(x * x for x in a[i:i + WINDOW * 2]) / (WINDOW * 2)) for i in range(0, len(a) - WINDOW * 2 + 1, WINDOW * 2)]


def db(x):
    return 20 * math.log10(x) if x > 0 else -99.0


def pct(sorted_list, p):
    return sorted_list[min(len(sorted_list) - 1, int(len(sorted_list) * p))] if sorted_list else float("nan")


def compare_notes(ref, port, verbose):
    """Pairs the notes; returns a summary dict and the sample offset between the two."""
    # With every slot held, a chord's later notes take the slots of its earlier ones.
    # Those sound for as long as the reference's 68000 takes to get to the later
    # note, and for no time at all in the port, which sets a whole chord up at once.
    # They are the notes that end inside the sequencer period (88 samples) they
    # began in, with their slot keyed on again at once.
    is_cut = lambda n: n[7] is not None and n[7] - n[0] < 80 and n[8] is not None and n[8] - n[7] <= 8
    cut = [n for n in ref if is_cut(n)]
    ref = [n for n in ref if not is_cut(n)]
    port = [n for n in port if not is_cut(n)]
    by_key = defaultdict(list)
    for n in port:
        by_key[(n[9], n[2], n[3], n[5])].append(n)
    pairs, missing = [], 0
    for n in ref:
        q = by_key[(n[9], n[2], n[3], n[5])]
        if q:
            pairs.append((n, q.pop(0)))
        else:
            missing += 1
    extra = sum(len(q) for q in by_key.values())
    # the reference's notes are behind the port's by the driver's start-up and by
    # the time it takes the 68000 to set a note up
    dts = sorted(r[0] - p[0] for r, p in pairs)
    offset = pct(dts, 0.5) if dts else 0
    reg_bad, examples = Counter(), {}
    slots_differ = 0
    for r, p in pairs:
        slots_differ += r[1] != p[1]
        for i in range(12):
            if (r[6][i] ^ p[6][i]) & MASK[i]:
                reg_bad[i] += 1
                examples.setdefault(i, (r, p))
    holds = sorted((p[7] - p[0]) - (r[7] - r[0]) for r, p in pairs if r[7] is not None and p[7] is not None)
    res = {
        "ref": len(ref), "port": len(port), "paired": len(pairs), "missing": missing, "extra": extra, "cut": len(cut),
        "offset": offset, "early": pct(dts, 0.01) - offset if dts else 0, "late": pct(dts, 0.99) - offset if dts else 0,
        "jitter": max((abs(d - offset) for d in dts), default=0),
        "slots": slots_differ, "regs": sum(reg_bad.values()), "reg_bad": reg_bad, "examples": examples,
        "hold_lo": pct(holds, 0.01), "hold_hi": pct(holds, 0.99), "hold_n": len(holds),
    }
    if verbose:
        print(f"notes   reference {res['ref']}, port {res['port']}: {res['paired']} paired, {missing} only in the "
              f"reference, {extra} only in the port")
        if cut:
            print(f"        (not counting {len(cut)} in the reference that lost their slot to a later note of the same chord)")
        print(f"        the reference keys on {offset} samples after the port (median); around that, "
              f"{-res['early']} early to {res['late']} late (1st-99th percentile), {res['jitter']} at most")
        print(f"        held for the same time within {res['hold_lo']} to {res['hold_hi']} samples ({res['hold_n']} notes)")
        print(f"        same slot: {res['paired'] - slots_differ} of {res['paired']}")
        if not reg_bad:
            print("        registers at key on: all twelve equal on every paired note")
        for i, n in sorted(reg_bad.items()):
            r, p = examples[i]
            print(f"        register {i} ({REGS[i]}) differs on {n} notes, e.g. at {r[0]} ch {r[2]} key {r[3]}: "
                  f"reference {r[6][i]:04x}, port {p[6][i]:04x}")
    return res, offset


def total_db(a):
    return db(math.sqrt(sum(x * x for x in a) / max(1, len(a))))


def compare(stage, sequence, variants, seconds, verbose=True, channels=True):
    data = (R.PRS / f"{stage}SEQ.BIN").read_bytes()
    playlist, parts, name = R.song(stage, R.seq_banks(data), sequence, variants)
    OUT.mkdir(parents=True, exist_ok=True)
    f = lambda tag: OUT / f"{name}_{tag}"
    if verbose:
        print(f"{name}: {seconds:g} s, playlist {' '.join('%02X' % b for b in playlist)}, "
              f"sequences {' '.join(hex(p) for p in parts)}")

    run_ref(stage, playlist, parts, seconds, f("ref_dry.wav"), f("ref.log"), dry=True)
    ref_notes, own_notes = port_notes(stage, playlist, parts, seconds, f("ref.log"), f("port_dry.wav"), f("port.log"))
    res, offset = compare_notes(ref_notes, own_notes, verbose)
    res["state"] = compare_state(snaps(f("ref.log")), snaps(f("port.log")), verbose)

    rd, pd = samples(f("ref_dry.wav")), samples(f("port_dry.wav"))
    run_ref(stage, playlist, parts, seconds, f("ref.wav"))
    R.render(stage, playlist, parts, f("port.wav"), seconds, quiet=True)
    rw, pw = samples(f("ref.wav")), samples(f("port.wav"))
    res["effect"] = (total_db(rw) - total_db(rd), total_db(pw) - total_db(pd))
    offset = max(0, offset)

    rows = [("mix+fx", rw, pw), ("mix dry", rd, pd)]
    if channels:
        used = set()
        for bank in parts:
            used.update(R.song_programs(data, bank))
        for ch in sorted(used):
            run_ref(stage, playlist, parts, seconds, f(f"ref_ch{ch:02}.wav"), solo=ch, dry=True)
            R.render(stage, playlist, parts, f(f"port_ch{ch:02}.wav"), seconds, "--dry", "--channel", str(ch), quiet=True)
            rows.append((f"ch {ch:2}", samples(f(f"ref_ch{ch:02}.wav")), samples(f(f"port_ch{ch:02}.wav"))))
    res["level"] = []
    if verbose:
        print(f"level   the effect DSP adds {res['effect'][0]:+.2f} dB to the reference's mix, {res['effect'][1]:+.2f} dB to the port's")
        print("        100 ms windows, dB; port - reference where both sound")
        print("        what      reference    port    median   10th..90th    only one sounds")
    for what, a, b in rows:
        ra, rb = rms(a[offset * 2:]), rms(b)
        d = sorted(db(y) - db(x) for x, y in zip(ra, rb) if x > 8 and y > 8)
        only = sum(1 for x, y in zip(ra, rb) if (x > 30) != (y > 30) and min(x, y) <= 8)
        row = (what, total_db(ra), total_db(rb), pct(d, 0.5), pct(d, 0.1), pct(d, 0.9), only, len(ra))
        res["level"].append(row)
        if verbose and d:
            print("        %-8s %8.1f %8.1f %8.2f  %6.2f..%-6.2f %6d of %d" % row)
        elif verbose:
            print("        %-8s silent in both" % what)
    return res


def main() -> int:
    global FAST
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("stage", nargs="?", choices=sorted(R.STAGES))
    ap.add_argument("sequence", nargs="?", type=int)
    ap.add_argument("--variant", default="0")
    ap.add_argument("--seconds", type=float, default=60)
    ap.add_argument("--all", action="store_true", help="every stage's song, a line each")
    ap.add_argument("--quick", action="store_true", help="skip the per-channel levels")
    ap.add_argument("--cpu-speed", type=int, default=FAST, help=f"how fast the reference's 68000 runs (default {FAST}x)")
    a = ap.parse_args()
    FAST = a.cpu_speed
    if not REF.exists():
        print("snd_compare: build the reference first: sh tools/build_snd_ref.sh", file=sys.stderr)
        return 2
    variants = [int(v) for v in a.variant.split(",")]
    if a.all:
        print("stage  notes ref/port  unpaired  reg diffs  lasting state diffs  timing 1%..99%  level dry/wet  effect")
        for stage in sorted(R.STAGES):
            r = compare(stage, None, variants, a.seconds, verbose=False, channels=False)
            print("%-5s %7d/%-7d %7d %9d %12d %13d..%-4d %+6.2f/%+.2f dB %+5.1f dB" % (
                stage, r["ref"], r["port"], r["missing"] + r["extra"], r["regs"], r["state"]["runs"], r["early"],
                r["late"], r["level"][1][3], r["level"][0][3], r["effect"][0]))
        return 0
    if not a.stage:
        ap.error("a stage, or --all")
    compare(a.stage, a.sequence, variants, a.seconds, channels=not a.quick)
    return 0


if __name__ == "__main__":
    sys.exit(main())
