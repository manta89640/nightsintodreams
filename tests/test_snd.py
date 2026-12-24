#!/usr/bin/env python3
"""Checks the port's sound player (port/common/snd.c).

Always:
  pitch    the pitch register for every key, with and without the driver's tables
           (uses the extracted SDDRVS.TSK when present)
  driver   the driver logic on a made-up sound file: playlist, timing, slots,
           level, pan and FM registers

With the reference built (sh tools/build_snd_ref.sh) and the game's files extracted,
for each stage's song against the real driver on an emulated SCSP:
  replay   the driver's own slot register writes, fed to the player's SCSP, must
           give the reference's output sample for sample, effect DSP included
  notes    the player's own notes must pair with the driver's one for one, on the
           same slots, with no slot register differing for 30 ms or more (the
           pitch, which follows a timer, may on under 1% of notes, by under 50 cents)
  effects  the same two with every sound effect of the stage started over the music,
           one every 150 ms on control numbers 1-7 in turn, every fourth stopped
           (tools/snd_render.py effect_script): the effects' notes, and the music's
           that they take slots from, must pair the same way
  links    and with the rising sounds of rings, chips and stars in a link (link_script)
  volumes  and with volumes, fades, level offsets and the effect inputs' pans (mix_script)
"""
import os
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import snd_compare as C
import snd_render as R

SECONDS = 20


def build(tmp: Path, name: str) -> Path:
    exe = tmp / name
    subprocess.run(["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Wno-unused-function", "-I", str(ROOT / "port"),
                    str(ROOT / "tests" / "snd" / f"{name}.c"), "-lm", "-o", str(exe)], check=True)
    return exe


def run(label: str, cmd: list) -> bool:
    r = subprocess.run(list(map(str, cmd)), capture_output=True, text=True)
    out = (r.stdout.strip() or r.stderr.strip()).replace("\n", "; ")
    print(f"test_snd: {label}: {'OK' if r.returncode == 0 else 'FAIL'} ({out})")
    return r.returncode == 0


def against_reference(tmp: Path, replay: Path) -> bool:
    jobs = []
    for stage in sorted(R.STAGES):
        seq = R.PRS / f"{stage}SEQ.BIN"
        if not seq.exists():
            continue
        playlist, parts, _ = R.song(stage, R.seq_banks(seq.read_bytes()), None, [0])
        for what, cmds in (("", ()), ("effects", R.effect_script(stage)), ("a link", R.link_script(stage)),
                           ("volumes", R.mix_script(stage))):
            work = tmp / f"{stage}{len(jobs)}"
            work.mkdir()
            jobs.append((work, replay, stage, playlist, parts, cmds, what))
    R.build()               # once, before the jobs that use it
    with ProcessPoolExecutor(max_workers=min(3, os.cpu_count() or 1)) as pool:
        return all(list(pool.map(check_stage, *zip(*jobs))))


def check_stage(tmp: Path, *job) -> bool:
    try:
        return compare_stage(tmp, *job)
    finally:
        shutil.rmtree(tmp)      # up to 40 MB a job


def compare_stage(tmp: Path, replay: Path, stage: str, playlist, parts, cmds, what="effects") -> bool:
    name = f"{stage} with {what}" if cmds else stage
    # at the Saturn's own speed, with the effect: what the SCSP makes of the driver's writes
    C.run_ref(stage, playlist, parts, SECONDS, tmp / "ref.wav", tmp / "ref.log", speed=1, ram=tmp / "ram.bin",
              cmds=cmds)
    whole = (tmp / "ref.wav").stat().st_size >= SECONDS * 44100 * 4 * 99 // 100
    if not whole:
        print(f"test_snd: replay {name}: FAIL (the reference is cut short: is the disk full?)")
    ok = whole and run(f"replay {name}", [replay, tmp / "ram.bin", tmp / "ref.log", tmp / "ref.wav", "dsp", R.DRIVER])
    # with a fast 68000: what the driver means to write, against what the player writes
    C.run_ref(stage, playlist, parts, SECONDS, None, tmp / "ref.log", dry=True, cmds=cmds)
    ref_notes, own_notes = C.port_notes(stage, playlist, parts, SECONDS, tmp / "ref.log", tmp / "port.wav",
                                        tmp / "port.log", cmds)
    n, _ = C.compare_notes(ref_notes, own_notes, False)
    st = C.compare_state(C.snaps(tmp / "ref.log"), C.snaps(tmp / "port.log"), False)
    lasting = sum(c for reg, c in st["by_reg"].items() if reg != 8)
    pitch = st["by_reg"].get(8, 0)
    # a note that starts within a few samples of a pitch pass can have its vibrato a pass out
    good = (n["missing"] == 0 and n["extra"] == 0 and n["slots"] == 0 and lasting == 0 and n["jitter"] < 441
            and pitch * 100 <= n["paired"] and st["cents"] < 50)
    effects = f", {sum(1 for x in ref_notes if x[9])} of them effects'" if cmds else ""
    print(f"test_snd: notes {name}: {'OK' if good else 'FAIL'} ({n['paired']} of {n['ref']} paired{effects}, "
          f"{n['slots']} on another slot, {lasting} lasting register differences, {pitch} of pitch "
          f"(at most {st['cents']:.1f} cents), {n['jitter']} samples off at most)")
    return ok and good


def main() -> int:
    with tempfile.TemporaryDirectory() as t:
        tmp = Path(t)
        ok = run("pitch", [build(tmp, "pitch")] + ([R.DRIVER] if R.DRIVER.exists() else []))
        ok &= run("driver", [build(tmp, "driver")])
        if C.REF.exists() and R.DRIVER.exists():
            ok &= against_reference(tmp, build(tmp, "replay"))
        else:
            print("test_snd: replay, notes: skipped (no reference: sh tools/build_snd_ref.sh; needs the extracted files)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
