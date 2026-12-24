"""Records a boss stage in the game itself, tick by tick (tools/sh2sys, see stage.py
there): its attract demo, or the same stage under any other input.

Each tick's record holds, as the game's big-endian bytes:
  nodes    every node of the first four lists, in order: (list, pool index, handler, body)
  pl, cam  the pool indices of the player and the camera
  r12, r13 the player's work blocks
  globals  GBR's block (1024 bytes)
  state    play_state (32 bytes), the score, chips_needed
  camera   the camera's statics, D_0602FF30..D_0602FF50
  boss     the bosses' work RAM, 0x060FE72C..0x060FE92C
  overlay  the parts of the boss's program that change (OVERLAY_RAM)
  light    the light slots, 0x060FEA2C..0x060FEF0C
  vram     the CRC-32 of VDP1 VRAM's shading (0xC000..0x10000) and colour tables (..0x19800)
  draws, sounds, points   as object_trace.py has them; sounds also has the
           positional ones ("near": control, bank, song, voice, its time, its volume) and CD tracks ("cd")

The start also has vdp1, the whole VRAM, and tables, the model and sprite textures'.

A step is (tick, what, arguments) and is done after that tick:
  ("poke", address, bytes)
Traces are kept in build/test_cache under a key of the files, the emulator, the input
and this file.
"""
import hashlib
import os
import pickle
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [os.path.join(ROOT, "tests"), os.path.join(ROOT, "tools")]

import object_trace  # noqa: E402
from sh2sys import demo_trace, saturn, stage as S  # noqa: E402
from object_trace import _hw, _node_index  # noqa: E402

STAGES = (1, 3, 5, 7, 9, 11)
TICKS = 1800
DEMO_BUFFER, DEMO_SIZE = 0x06073000, 0x9000
DEMO_TIMER = 0x060D9076
BOSS_RAM = (0x060FE72C, 0x200)
CAM_STATICS = (0x0602FF30, 0x20)
OVERLAY = 0x060C0000
OVERLAY_RAM = {1: ((0x060C0000, 0x22C), (0x060C3C5C, 0xE0))}
LIGHT_SLOTS = (0x060FEA2C, 0x4E0)
TEX_TABLES = ((0x060ED000, 0x1800), (0x060EE800, 0x800))
SND_NEAR, CD_PLAY = 0x0600E968, 0x06006A20

_rd = saturn.SaturnSys.rd


def _rd_masked(self, a, n):
    """math_atan2 of no direction at all reads 0x1600A602: outside the memory map, but as the
    SH-2's bus has no such address lines, the word before its table."""
    return _rd(self, a & 0x07FFFFFF if 0x16000000 <= a < 0x18000000 else a, n)


saturn.SaturnSys.rd = _rd_masked


def pads(holds, ticks=5264):
    """A DEMO buffer: holds is [(tick, buttons, stick x, stick y)], each until the next;
    a stick of None is a pad without one."""
    out = bytearray(7)
    k = -1
    for t in range(min(ticks, DEMO_SIZE // 7 - 1)):
        while k + 1 < len(holds) and holds[k + 1][0] <= t:
            k += 1
        _, held, x, y = holds[max(k, 0)]
        if x is None:
            out += bytes((4, held >> 8, held & 0x7F, 0x80, 0x80, 0, 0))
        else:
            out += bytes((7, held >> 8, held & 0x7F, x, y, 0, 0))
    return bytes(out).ljust(DEMO_SIZE, b"\0")


def _files(stage):
    n = stage // 2 + 1
    return [os.path.join(S.FILES_DIR, "0NIGHTS")] + \
        [os.path.join(S.PRS_DIR, f + ".BIN") for f in ("PRG%dM" % n, "DEMO%02d" % stage, "RD%dMH" % n)]


def _key(stage, ticks, pad, steps, timer):
    h = hashlib.sha1()
    here = os.path.join(ROOT, "tools", "sh2sys")
    paths = _files(stage) + [os.path.join(here, n) for n in sorted(os.listdir(here)) if n.endswith(".py")]
    for path in paths + [os.path.abspath(__file__), os.path.abspath(object_trace.__file__)]:
        with open(path, "rb") as f:
            h.update(f.read())
    h.update(repr((stage, ticks, pad, steps, timer)).encode())
    return h.hexdigest()[:16]


class Watch(object_trace.Watch):
    def hook_all(self, s):
        self.hook_draws(s)
        self.hook_points(s)

        def near(s):
            self.sounds.append((s.pr - 4, "near", s.r[4] & 0xFF, s.r[5] & 0xFF, s.r[6] & 0xFF,
                                s.r[8] & 0xFFFF, s.r[9] & 0xFFFF, s.r[10] & 0xFF))
            return S.TAP
        s.hooks[SND_NEAR] = near

    def hook_load(self, s):
        self.hook_sounds(s)

        def cd(s):
            self.sounds.append((s.pr - 4, "cd", s.r[4] & 0xFF))
            return S.TAP
        s.hooks[CD_PLAY] = cd


def _nodes(s):
    out = []
    for lid in range(4):
        node, n = s.rd(object_trace.OBJ_LISTS + 8 * lid, 4), 0
        while node and not node & 0x80000000 and n < 384:
            raw = _hw(s, node, 96)
            out.append((lid, (node - object_trace.OBJ_POOL) // 96, int.from_bytes(raw[12:16], "big"), raw[16:]))
            node, n = int.from_bytes(raw[:4], "big"), n + 1
    return out


def snapshot(s, watch):
    draws, sounds, points = watch.take()
    return {"nodes": _nodes(s), "draws": draws, "sounds": sounds, "points": points,
            "pl": _node_index(s.rd(demo_trace.PLAYER_OBJ, 4)), "cam": _node_index(s.rd(demo_trace.CAM_OBJ, 4)),
            "r12": _hw(s, demo_trace.R12, 64), "r13": _hw(s, demo_trace.R13, 64), "globals": _hw(s, S.GBR, 1024),
            "state": _hw(s, object_trace.PLAY_STATE, 32) + _hw(s, object_trace.SCORE, 4) +
            _hw(s, object_trace.CHIPS_NEEDED, 4), "camera": _hw(s, *CAM_STATICS), "boss": _hw(s, *BOSS_RAM),
            "light": _hw(s, *LIGHT_SLOTS),
            "vram": (zlib.crc32(s.vdp1[0xC000:0x10000]), zlib.crc32(s.vdp1[0x10000:0x19800])),
            "overlay": [_hw(s, *r) for r in OVERLAY_RAM.get(s.rd(S.GBR + 0x14, 1), ())]}


def record(stage, ticks=TICKS, pad=None, steps=(), timer=None):
    """{"loading_frames", "load_sounds", "first": the start, "ticks": [each tick]}. pad: the
    input in place of the demo's; timer: how long the demo may last. Ends early if the game
    leaves the stage."""
    path = os.path.join(demo_trace.CACHE_DIR, "boss%02d_%s.pkl.z" % (stage, _key(stage, ticks, pad, steps, timer)))
    if os.path.exists(path):
        with open(path, "rb") as f:
            return pickle.loads(zlib.decompress(f.read()))
    watch = Watch()
    init = S.SaturnSys.__init__

    def hooked(self, *a, **k):      # the stage loads in StageSys(): watch from the start
        init(self, *a, **k)
        watch.hook_load(self)
    S.SaturnSys.__init__ = hooked
    try:
        s = S.StageSys(stage)
    finally:
        S.SaturnSys.__init__ = init
    watch.hook_all(s)
    if pad is not None:
        o = DEMO_BUFFER - 0x06000000
        s.hwram[o:o + DEMO_SIZE] = pad
    if timer is not None:
        s.wr(DEMO_TIMER, 2, timer)
    out = {"loading_frames": s.loading_frames, "load_sounds": watch.take()[1], "ticks": []}
    out["first"] = snapshot(s, watch)
    out["first"].update(vdp1=bytes(s.vdp1), tables=[_hw(s, *r) for r in TEX_TABLES])

    def on_tick(s, t):
        out["ticks"].append(snapshot(s, watch))
        for at, what, addr, data in steps:
            if at == t:
                for k, b in enumerate(data):
                    s.wr(addr + k, 1, b)
    s.play(on_tick, ticks)
    out["mode"] = s.rd(S.GBR, 1)
    del out["ticks"][ticks:]
    os.makedirs(demo_trace.CACHE_DIR, exist_ok=True)
    with open(path + ".tmp%d" % os.getpid(), "wb") as f:
        f.write(zlib.compress(pickle.dumps(out), 6))
    os.replace(f.name, path)
    return out


if __name__ == "__main__":
    for st in [int(a) for a in sys.argv[1:]] or STAGES:
        r = record(st)
        print(st, len(r["ticks"]), "ticks, then game mode", r["mode"])
