"""Records what the game's stage objects do, tick by tick, while it plays an
attract demo in tools/sh2sys (see stage.py there).

Each tick's record holds, as the game's big-endian bytes:
  state  play_state (32 bytes), then the score, the mare's score, chips_needed,
         the acrobat ring's ticks (D_060FFE70), GBR's bonus-time flags
         (GBR+108) and the RNG (GBR+752)
  nodes  every node of the manager, stage and effect lists, in order: (list,
         pool index, spawn status pointer, handler, 80-byte body)
  draws  each model and sprite drawn, in order: (kind, pool index of the object
         in r1, model or sprite set, frame, CRC-32 of the model's points,
         48-byte matrix)
  sounds each call to the sequence driver: (call site, name, arguments)
The sounds of the stage's loading are on tick -1 (`load_sounds`).

Traces are cached in build/test_cache, keyed by the game's files, the emulator
and this file.
"""
import hashlib
import os
import pickle
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))

from sh2sys import demo_trace, stage as S  # noqa: E402

OBJ_POOL = 0x060D0000
OBJ_LISTS = 0x060FFFA0
PLAY_STATE = 0x060FFE50
SCORE, MARE_SCORE, CHIPS_NEEDED = 0x060FFE90, 0x060FFE98, 0x060FFEC0
ACROBAT = 0x060FFE70
GBR_MTX = S.GBR + 0x78

MODEL_DRAWS = {0x0601F434: "model", 0x0601F4A0: "model_color"}
SPRITE_DRAWS = {0x06020906: "billboard", 0x060208FA: "billboard_unscaled"}
SOUNDS = {0x0600E4C4: ("start", 3), 0x0600E4F6: ("stop", 1),
          0x0600E844: ("transpose", 2), 0x0600E868: ("pan", 2)}


# The points: linked, plain, shown bigger, and a link alone (r0 the base, r9 the times).
SCORE_CALLS = (0x0601A2BC, 0x0601A27C, 0x0601A520, 0x0601A294)
# The Capture's colours; the ground's slide; Soft Museum's ripples.
MORE = ((0x0603FAE0, 32), (0x06024F20, 4), (0x060BF228, 4))


def _hw(s, addr, n):
    o = addr - 0x06000000
    return bytes(s.hwram[o:o + n])


def _node_index(body):
    off = body - 16 - OBJ_POOL
    return off // 96 if off >= 0 and off % 96 == 0 and off < 384 * 96 else -1


class Watch:
    def __init__(self):
        self.draws, self.sounds, self.points = [], [], []

    def hook_points(self, s):
        for addr in SCORE_CALLS:
            s.hooks[addr] = self._points(addr)

    def _points(self, addr):
        def hook(s):
            self.points.append((s.pr - 4, addr, s.r[0], s.r[9]))
            return S.TAP
        return hook

    def hook_sounds(self, s):
        for addr, (name, n) in SOUNDS.items():
            s.hooks[addr] = self._sound(name, n)

    def hook_draws(self, s):
        for addr, name in MODEL_DRAWS.items():
            s.hooks[addr] = self._model(name)
        for addr, name in SPRITE_DRAWS.items():
            s.hooks[addr] = self._sprite(name)

    def _sound(self, name, n):
        def hook(s):
            # snd_seq_start does nothing in demo modes above 0x7F
            if name != "start" or s.rd(S.GBR + 0x6B, 1) < 0x80:
                self.sounds.append((s.pr - 4, name) + tuple(r & 0xFF for r in s.r[4:4 + n]))
            return S.TAP
        return hook

    def _model(self, name):
        def hook(s):
            idx, addr = _node_index(s.r[1]), s.r[2]
            points, n = s.rd(addr, 4), s.rd(addr + 4, 4) + (name == "model_color")
            crc = 0
            if 0x06000000 <= points < 0x06100000 - 12 * n and n < 512:
                crc = zlib.crc32(_hw(s, points, 12 * n))
            self.draws.append((name, idx, addr, 0, crc, _hw(s, s.rd(GBR_MTX, 4), 48)))
            return S.TAP
        return hook

    def _sprite(self, name):
        def hook(s):
            b = s.r[1]
            self.draws.append((name, _node_index(b), s.rd(b + 44, 4), s.rd(b + 20, 2), 0,
                               _hw(s, s.rd(GBR_MTX, 4), 48)))
            return S.TAP
        return hook

    def take(self):
        out = self.draws, self.sounds, self.points
        self.draws, self.sounds, self.points = [], [], []
        return out


def _nodes(s):
    out = []
    for lid in (1, 2, 3):
        node, n = s.rd(OBJ_LISTS + 8 * lid, 4), 0
        while node and not node & 0x80000000 and n < 384:
            raw = _hw(s, node, 96)
            out.append((lid, (node - OBJ_POOL) // 96, int.from_bytes(raw[8:12], "big"),
                        int.from_bytes(raw[12:16], "big"), raw[16:]))
            node, n = int.from_bytes(raw[:4], "big"), n + 1
    return out


def _snapshot(s, watch):
    draws, sounds, points = watch.take()
    state = (_hw(s, PLAY_STATE, 32) + _hw(s, SCORE, 4) + _hw(s, MARE_SCORE, 4) + _hw(s, CHIPS_NEEDED, 4) +
             _hw(s, ACROBAT, 2) + _hw(s, S.GBR + 108, 1) + _hw(s, S.GBR + 752, 4))
    return {"state": state, "nodes": _nodes(s), "draws": draws, "sounds": sounds,
            "points": points, "globals": _hw(s, S.GBR, 1024), "more": [_hw(s, a, n) for a, n in MORE]}


def _key(stage, ticks):
    h = hashlib.sha1(demo_trace._key(stage, ticks).encode())
    with open(os.path.join(S.PRS_DIR, "PRG%dP.BIN" % (stage // 2 + 1)), "rb") as f:
        h.update(f.read())
    with open(os.path.abspath(__file__), "rb") as f:
        h.update(f.read())
    return h.hexdigest()[:16]


def record(stage, ticks=3600):
    """{"loading_frames", "load_sounds", "ticks": [each tick's record]}"""
    path = os.path.join(demo_trace.CACHE_DIR, "objects%02d_%d_%s.pkl.z" % (stage, ticks, _key(stage, ticks)))
    if os.path.exists(path):
        with open(path, "rb") as f:
            return pickle.loads(zlib.decompress(f.read()))
    watch = Watch()
    init = S.SaturnSys.__init__

    def hooked(self, *a, **k):      # the stage loads in StageSys(): watch from the start
        init(self, *a, **k)
        watch.hook_sounds(self)
    S.SaturnSys.__init__ = hooked
    try:
        s = S.StageSys(stage)
    finally:
        S.SaturnSys.__init__ = init
    watch.hook_draws(s)
    watch.hook_points(s)
    result = {"loading_frames": s.loading_frames, "load_sounds": watch.take()[1], "ticks": []}
    result["first"] = _snapshot(s, watch)
    s.play(lambda s, t: result["ticks"].append(_snapshot(s, watch)), ticks)
    os.makedirs(demo_trace.CACHE_DIR, exist_ok=True)
    with open(path + ".tmp", "wb") as f:
        f.write(zlib.compress(pickle.dumps(result), 1))
    os.replace(path + ".tmp", path)
    return result


def record_all(ticks=3600):
    from concurrent.futures import ProcessPoolExecutor
    with ProcessPoolExecutor(max_workers=min(6, os.cpu_count() or 1)) as pool:
        list(pool.map(_record_only, [(st, ticks) for st in demo_trace.DEMO_FILES]))


def _record_only(job):
    record(*job)


if __name__ == "__main__":
    record_all(int(sys.argv[1]) if len(sys.argv) > 1 else 3600)
