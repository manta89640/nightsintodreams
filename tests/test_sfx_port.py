#!/usr/bin/env python3
"""Checks the port's sound effect calls (port/common/sfx.h) against the game's.

tests/object_trace.py records the game's calls that start and stop sequences,
transpose and pan them in each normal stage's attract demo: the tick, the call
site, the arguments. The port plays the same demo in test_objects_port.py's
harness with its calls noted. The game's calls from the sites the port has
(SITES) must be the port's calls, tick for tick and in order. The other sites
belong to game code the port doesn't have; they are counted.
"""
import os
import sys
import tempfile
from collections import Counter
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [os.path.join(ROOT, "tests"), os.path.join(ROOT, "tools")]
import object_trace
import test_objects_port

# The calls (jsr) the port makes too, and where (port/common/player.c, stage.c)
SITES = {
    0x06018878,                                        # paraloop formed
    0x060235E0, 0x0602363A, 0x06023668, 0x06023694,    # the child's jump
    0x06023764, 0x06023790, 0x060237C2,                # a held jump's bounce on landing
    0x060241D2,                                        # NiGHTS' dash
    0x0602427E, 0x0602429C, 0x06024374, 0x06024394,    # its end
    0x06026A9E, 0x06022AE4,                            # holding on to an object, and letting go
    0x06024B96,                                        # the L+R loop
    0x06032520,                                        # the dream's opening
    0x06033370,                                        # the Ideya closing in
    0x06034796,                                        # Nightmaren #1 arriving at player
    0x0603E486,                                        # dualizing at the Ideya Palace
    0x0603F13C, 0x0603F6B6, 0x0603F8D0, 0x0603F900,    # the Ideya Capture coming, breaking, its petals
    0x0603F93E, 0x0603F960,                            # and going (capture.c)
    0x06040598,                                        # booster
    0x06042978,                                        # blue chip direct pickup
    0x06042BF4,                                        # yellow star direct pickup
    0x060B0716,                                        # Ocean geyser
    0x060B0E48, 0x060B0EA8,                            # Ocean launcher
    0x060BAB80,                                        # Alps waterfall stream
    0x060BD35A, 0x060BD9B2, 0x060BDA38, 0x060BDDA6,    # Rubber's spring, capsule, squeeze gate,
    0x060BE292, 0x060BEA28, 0x060BEBFA,                # cannon, platform (museum.c)
    0x060BEDEA, 0x060BEE20, 0x060BEE6C,    # and its tricks
    0x060BEE98, 0x060BEEF0, 0x060BF168,
    0x060260FE,                                        # a dash ended by a bounce
    0x060BBFEC,                                        # Magnet's magnet pops
    0x060254A0,                                        # NiGHTS hurt
    0x0601A30E, 0x0601A32E,                            # a link's note and side (score.c)
    0x06040354, 0x0604082E, 0x0604086C, 0x060408AC,    # rings and star rings (rings.c)
    0x0603DB2C, 0x0603EA4E, 0x0603E164,                # the palace: locked, a Nightmaren leaving, the end
    0x060406BE, 0x0604414A,                            # course booster, hoop (boosters.c)
    0x06042EF4, 0x0604493A, 0x06044BF2,                # hidden bonus, number gate and its burst (objects.c)
    0x06042AD0, 0x06042D0E,                            # chips and stars a paraloop pulled in
    0x060416F8, 0x06041748,                            # chips a tree dropped (items.c)
    0x06043C2A, 0x06043C50, 0x060BDD9A,                # switches (objects.c)
    0x0602C55E, 0x0602581E, 0x06041396, 0x06035508,    # the time up: the fall, the chips, the clock's light
    0x060BD754,                                        # Splash Garden's flower bursting
    0x06025A9A, 0x06025AC0, 0x06025AE8, 0x06025B18, 0x06025B48,    # the child's steps
    0x06025B78, 0x06025BA8, 0x06025BD8,
}

# The sounds that get louder nearby all play on number 6 (port/common/sfx_near.c), but for the
# alarm clock's. In the demos the game asks for them and starts none, so they are left out.
CLOCK_RINGS = ("start", 7, 1, 56)
NEAR = 6


def check(exe, stage):
    game = object_trace.record(stage)
    calls = [(-1, c[0], c[1:]) for c in game["load_sounds"]]
    for t, tick in enumerate(game["ticks"]):
        calls += [(t, c[0], c[1:]) for c in tick["sounds"]]
    ported = lambda site: site in SITES or test_objects_port.of_an_enemy(stage, site)
    ours = [(t, c) for t, site, c in calls if ported(site)]
    others = Counter(site for _t, site, _c in calls if not ported(site))
    port = [(t, c) for t, tick in enumerate(test_objects_port.run_port(exe, stage, game), -1) for c in tick.sounds
            if not (c[0] == "start" and c[1] == NEAR) and c != CLOCK_RINGS]
    return ours, port, others


def main():
    stages = test_objects_port.STAGES
    with tempfile.TemporaryDirectory() as tmp:
        exe = test_objects_port.build(tmp)
        with ThreadPoolExecutor(len(stages)) as pool:
            results = list(pool.map(lambda stage: check(exe, stage), stages))
    ok = True
    for stage, (game, port, others) in zip(stages, results):
        good = game == port
        ok &= good
        print(f"test_sfx_port: DEMO{stage:02d}: {'OK' if good else 'FAIL'} ({len(game)} calls over "
              f"{test_objects_port.TICKS} ticks the same; {sum(others.values())} from sites not ported: "
              f"{' '.join('%08X' % a for a in sorted(others))})")
        if not good:
            for k, (g, p) in enumerate(zip(game + [None] * len(port), port + [None] * len(game))):
                if g != p:
                    print(f"    first difference, call {k}: game {g}, port {p}")
                    break
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
