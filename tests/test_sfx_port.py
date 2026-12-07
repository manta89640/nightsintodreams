#!/usr/bin/env python3
"""Checks the port's sound effect calls (port/common/sfx.h) against the game's.

For each normal stage's attract demo, the game runs in tools/sh2sys as for
tests/test_game_port.py, with its calls to snd_seq_start (0x0600E4C4) and
snd_seq_stop (0x0600E4F6) noted: the tick, the call site, the arguments. The
port plays the same demo (stage_demo_init, stage_demo_tick) with its calls to
sfx_play and sfx_stop noted. Over the ticks the port is exact for (test_game_
port.py's EXACT_TICKS), the game's calls from the sites the port has (SITES)
must be the port's calls, tick for tick and in order. The other sites belong to
game code the port doesn't have; they are counted.
"""
import os
import subprocess
import sys
import tempfile
from collections import Counter
from concurrent.futures import ProcessPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "tests"))

PORT_COMMON = os.path.join(ROOT, "port", "common")
SND_SEQ_START, SND_SEQ_STOP = 0x0600E4C4, 0x0600E4F6

# The calls (jsr) the port makes too, and where (port/common/player.c, stage.c)
SITES = {
    0x06018878,                                        # paraloop formed
    0x060235E0, 0x0602363A, 0x06023668, 0x06023694,    # the child's jump
    0x06023764, 0x06023790, 0x060237C2,                # a held jump's bounce on landing
    0x060241D2,                                        # NiGHTS' dash
    0x0602427E, 0x0602429C, 0x06024374, 0x06024394,    # its end
    0x06022AE4,                                        # letting go of a held object
    0x06024B96,                                        # the L+R loop
    0x06032520,                                        # the dream's opening
    0x06033370,                                        # the Ideya closing in
    0x06034796,                                        # Nightmaren #1 arriving at player
    0x0603E486,                                        # dualizing at the Ideya Palace
    0x0603F6B6,                                        # Ideya Capture #0 breaking
    0x06040598,                                        # booster
    0x06042978,                                        # blue chip direct pickup
    0x06042BF4,                                        # yellow star direct pickup
    0x060B0716,                                        # Ocean geyser
    0x060B0E48, 0x060B0EA8,                            # Ocean launcher
    0x060BAB80,                                        # Alps waterfall stream
    0x060BD35A,                                        # Rubber spring
    0x060B903C, 0x060B92D2, 0x060B92F8,                # Magnet grabber: grab, throw, shaken off
    0x060BBFEC,                                        # Magnet's magnet pops
    0x060254A0,                                        # NiGHTS hurt
}

HARNESS = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sfx.h"
#include "stage.h"
#include "terrain.h"

/* terrain.c's drawing, which isn't run here, wants the landscape's */
const uint8_t *land_patch(const struct land *l, unsigned g, unsigned row, unsigned col)
{
    (void)l; (void)g; (void)row; (void)col;
    return NULL;
}

static int tick = -1;

static void play(void *user, unsigned ctl, unsigned bank, unsigned song)
{
    (void)user;
    printf("%d start %u %u %u\n", tick, ctl, bank, song);
}

static void stop(void *user, unsigned ctl)
{
    (void)user;
    printf("%d stop %u\n", tick, ctl);
}

static uint8_t *slurp(const char *path, uint32_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "cannot read %s\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END);
    *size = (uint32_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*size ? *size : 1);
    if (fread(b, 1, *size, f) != *size)
        exit(2);
    fclose(f);
    return b;
}

int main(int argc, char **argv)
{
    if (argc != 10)
        return 2;
    static const struct sfx_sink sink = { play, stop, NULL };
    struct stage_files f;
    memset(&f, 0, sizeof f);
    f.nights = slurp(argv[1], &f.nights_size);
    f.prg = slurp(argv[2], &f.prg_size);
    f.grd_mut = slurp(argv[3], &f.grd_size);
    f.grd = f.grd_mut;
    f.plmot = slurp(argv[4], &f.plmot_size);
    f.demo = slurp(argv[5], &f.demo_size);
    if (strcmp(argv[6], "-") != 0)
        f.rd_hdr = slurp(argv[6], &f.rd_hdr_size);
    sfx_route(&sink);
    static struct stage_play sp;
    stage_demo_init(&sp, &f, (uint8_t)atoi(argv[7]), atoi(argv[8]));
    for (tick = 0; tick < atoi(argv[9]); tick++)
        stage_demo_tick(&sp);
    return 0;
}
"""


def build(tmp):
    src, exe = os.path.join(tmp, "harness.c"), os.path.join(tmp, "harness")
    with open(src, "w") as f:
        f.write(HARNESS)
    from test_game_port import PORT_SOURCES
    subprocess.run(["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror", f"-I{PORT_COMMON}", src] +
                   PORT_SOURCES + ["-o", exe], check=True)
    return exe


def game_calls(stage, ticks):
    """(tick, site, call) of the game's sound calls: -1 for the stage loader's."""
    from sh2sys import stage as S
    calls = []
    s_ref = {}

    def note(kind):
        def hook(s):
            if kind == "stop" or s.rd(S.GBR + 0x6B, 1) < 0x80:     # snd_seq_start's own check
                args = (s.r[4] & 0xFF, s.r[5] & 0xFF, s.r[6] & 0xFF) if kind == "start" else (s.r[4] & 0xFF,)
                calls.append((s_ref.get("tick", -1), s.pr - 4, (kind,) + args))
            return S.TAP
        return hook

    # the loader runs in StageSys(); hook before it by patching the class's hooks dict on creation
    orig_init = S.SaturnSys.__init__

    def init(self, *a, **k):
        orig_init(self, *a, **k)
        self.hooks[SND_SEQ_START] = note("start")
        self.hooks[SND_SEQ_STOP] = note("stop")
    S.SaturnSys.__init__ = init
    try:
        s = S.StageSys(stage)
    finally:
        S.SaturnSys.__init__ = orig_init
    loading = s.loading_frames

    def on_tick(s, t):
        s_ref["tick"] = t + 1
    s_ref["tick"] = 0
    s.play(on_tick, ticks)
    return calls, loading


def port_calls(exe, stage, loading, ticks):
    from test_game_port import NORMAL_STAGE_PRG, GRD_STEMS, PRS_DIR, FILES_DIR
    from sh2sys import demo_trace
    rd_hdr = os.path.join(PRS_DIR, "RD2PH.BIN") if stage == 2 else "-"
    files = [os.path.join(FILES_DIR, "0NIGHTS"), os.path.join(PRS_DIR, NORMAL_STAGE_PRG[stage]),
             os.path.join(PRS_DIR, "GRD%s.BIN" % GRD_STEMS[stage]), os.path.join(PRS_DIR, "PLMOT.BIN"),
             os.path.join(PRS_DIR, demo_trace.DEMO_FILES[stage] + ".BIN"), rd_hdr]
    out = subprocess.check_output([exe] + files + [str(stage), str(loading), str(ticks)], text=True)
    calls = []
    for line in out.splitlines():
        f = line.split()
        calls.append((int(f[0]), (f[1],) + tuple(int(x) for x in f[2:])))
    return calls


def check(exe, stage, ticks):
    game, loading = game_calls(stage, ticks)
    port = port_calls(exe, stage, loading, ticks)
    ours = [(t, c) for t, site, c in game if site in SITES]
    others = Counter(site for _t, site, _c in game if site not in SITES)
    return ours, port, others


def main():
    from test_game_port import EXACT_TICKS
    stages = sorted(EXACT_TICKS)
    with tempfile.TemporaryDirectory() as tmp:
        exe = build(tmp)
        with ProcessPoolExecutor() as pool:
            results = list(pool.map(check, [exe] * len(stages), stages, [EXACT_TICKS[s] for s in stages]))
    ok = True
    for stage, (game, port, others) in zip(stages, results):
        good = game == port
        ok &= good
        print(f"test_sfx_port: DEMO{stage:02d}: {'OK' if good else 'FAIL'} ({len(game)} calls over "
              f"{EXACT_TICKS[stage]} ticks the same; {sum(others.values())} from sites not ported: "
              f"{' '.join('%08X' % a for a in sorted(others))})")
        if not good:
            for k, (g, p) in enumerate(zip(game + [None] * len(port), port + [None] * len(game))):
                if g != p:
                    print(f"    first difference, call {k}: game {g}, port {p}")
                    break
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
