"""Records what the game does to NiGHTS and the camera, tick by tick, while
it plays an attract-mode demo in tools/sh2sys (see stage.py).

Each tick's record holds, as the game's big-endian bytes:
  pl     the player object body (80 bytes, *player_obj)
  r12    the player work block D_06021A3C (64 bytes)
  r13    the player work block D_06021A7C (64 bytes)
  cam    the camera object body (80 bytes, *cam_obj)
  gcam   GBR_CAM_X .. GBR_CAM_FLAGS (GBR+0xA0 .. +0xD4)
  lists  for each object list, its (pool index, handler) pairs in order
  pl_idx, cam_idx  the pool indices of the player and camera objects
  morph  CRC-32 of NiGHTS' morph buffers (D_06026B00 .. D_060288C4)
  light  light slots 0 and 1 as the player's and the palace NiGHTS'
         func_06028904 read them: each a
         direction (D_060FEAAC + 12 * slot) and 64 colours (D_060FEB0C + 128 * slot)
  draw   each poly_draw_model call made with the player or the palace's
         NiGHTS (player_obj_p2): the model's address, then the top matrix
  gouraud  CRC-32 of the Gouraud colours their draws wrote
The start snapshot also has loading_frames: how many loading-screen frames
ran while the stage loaded (with the CD instant here; a real CD takes longer).
Traces are cached in build/test_cache, keyed by the game files and the
emulator's source.
"""
import hashlib
import os
import pickle
import zlib

from .saturn import TAP
from .stage import StageSys, ROOT, PRS_DIR, FILES_DIR

PLAYER_OBJ = 0x060F3064
CAM_OBJ = 0x060F309C
R12 = 0x06021A3C
R13 = 0x06021A7C
GBR_CAM = (0x060FFCA0, 0x060FFCD4)
OBJ_POOL = 0x060D0000
OBJ_LISTS = 0x060FFFA0
CACHE_DIR = os.path.join(ROOT, "build", "test_cache")
MORPH_RAM = (0x06026B00, 0x060288C4)
LIGHT0_DIR = 0x060FEAAC       # light slot 0: the player's
LIGHT0_RAMP = 0x060FEB0C
LIGHT1_DIR = 0x060FEAB8       # slot 1: every other body's
LIGHT1_RAMP = 0x060FEB8C
PLAYER_OBJ_P2 = 0x060F3068
PLAYER_DRAW = 0x06028904      # func_06028904: the player's light, form and anim step
POLY_DRAW_MODEL = 0x0601F434
GBR = 0x060FFC00
GBR_GOURAUD_PTR = GBR + 0x70
GBR_MTX = GBR + 0x78
DEMO_FILES = {0: "DEMO00", 2: "DEMO02", 4: "DEMO04", 6: "DEMO06", 8: "DEMO08", 10: "DEMO10"}


def _hw(s, addr, n):
    o = addr - 0x06000000
    return bytes(s.hwram[o:o + n])


def obj_lists(s):
    out = []
    for k in range(8):
        node = s.rd(OBJ_LISTS + 8 * k, 4)
        items = []
        while node and not node & 0x80000000 and len(items) < 400:
            items.append(((node - OBJ_POOL) // 96, s.rd(node + 12, 4)))
            node = s.rd(node, 4)
        out.append(tuple(items))
    return tuple(out)


class DrawWatch:
    """Hooks that record the player's and the palace NiGHTS' draws within a
    tick."""

    def __init__(self, s):
        self.reset()
        s.hooks[PLAYER_DRAW] = self._player_draw
        s.hooks[POLY_DRAW_MODEL] = self._poly_draw

    def reset(self):
        self.light = bytes(280)
        self.draw = []
        self.ranges = []      # [start, end] of each body's Gouraud colours

    def _watched(self, s):
        return s.r[1] in (s.rd(PLAYER_OBJ, 4), s.rd(PLAYER_OBJ_P2, 4))

    def _player_draw(self, s):
        if self._watched(s):
            # Each body's slot, as it reads it: 0 for the player, 1 for the rest.
            if s.r[1] == s.rd(PLAYER_OBJ, 4):
                self.light = _hw(s, LIGHT0_DIR, 12) + _hw(s, LIGHT0_RAMP, 128) + self.light[140:]
            else:
                self.light = self.light[:140] + _hw(s, LIGHT1_DIR, 12) + _hw(s, LIGHT1_RAMP, 128)
            g = s.rd(s.r[1] + 28, 2) * 8
            self.ranges.append([g, g])
        return TAP

    def _poly_draw(self, s):
        if self._watched(s) and self.ranges:
            m = s.rd(GBR_MTX, 4)
            self.draw.append(s.r[2].to_bytes(4, "big") + _hw(s, m, 48))
            self.ranges[-1][1] = s.rd(GBR_GOURAUD_PTR, 4) & 0x7FFFF
        return TAP

    def gouraud(self, s):
        return b"".join(bytes(s.vdp1[a:b]) for a, b in self.ranges if b > a)


def snapshot(s, watch=None):
    pl = s.rd(PLAYER_OBJ, 4)
    cam = s.rd(CAM_OBJ, 4)
    draw = {}
    if watch is not None:
        draw = {"light": watch.light, "draw": b"".join(watch.draw),
                "gouraud": zlib.crc32(watch.gouraud(s)).to_bytes(4, "big")}
        watch.reset()
    return {
        "morph": zlib.crc32(_hw(s, MORPH_RAM[0], MORPH_RAM[1] - MORPH_RAM[0])).to_bytes(4, "big"),
        **draw,
        "pl": _hw(s, pl, 80) if pl else b"",
        "r12": _hw(s, R12, 64),
        "r13": _hw(s, R13, 64),
        "cam": _hw(s, cam, 80) if cam else b"",
        "gcam": _hw(s, GBR_CAM[0], GBR_CAM[1] - GBR_CAM[0]),
        "lists": obj_lists(s),
        "pl_idx": (pl - 16 - OBJ_POOL) // 96 if pl else -1,
        "cam_idx": (cam - 16 - OBJ_POOL) // 96 if cam else -1,
    }


def _key(stage, ticks):
    h = hashlib.sha1()
    for path in (os.path.join(FILES_DIR, "0NIGHTS"),
                 os.path.join(PRS_DIR, DEMO_FILES[stage] + ".BIN")):
        with open(path, "rb") as f:
            h.update(f.read())
    here = os.path.dirname(os.path.abspath(__file__))
    for name in sorted(os.listdir(here)):
        if name.endswith(".py"):
            with open(os.path.join(here, name), "rb") as f:
                h.update(f.read())
    h.update(b"%d %d" % (stage, ticks))
    return h.hexdigest()[:16]


def record(stage, ticks, use_cache=True):
    """Returns (start, ticks): the snapshot after the stage loader, then one
    per tick, up to `ticks` or until the demo ends."""
    path = os.path.join(CACHE_DIR, "demo%02d_%d_%s.pkl" % (stage, ticks, _key(stage, ticks)))
    if use_cache and os.path.exists(path):
        with open(path, "rb") as f:
            return pickle.load(f)
    s = StageSys(stage)
    start = snapshot(s)
    start["loading_frames"] = s.loading_frames
    recs = []
    watch = DrawWatch(s)
    s.play(lambda s, t: recs.append(snapshot(s, watch)), ticks)
    result = (start, recs[:ticks])
    if use_cache:
        os.makedirs(CACHE_DIR, exist_ok=True)
        with open(path + ".tmp", "wb") as f:
            pickle.dump(result, f)
        os.replace(path + ".tmp", path)
    return result
