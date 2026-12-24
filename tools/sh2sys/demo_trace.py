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
  lights CRC-32 of the light manager's slots, directions and ramps
         (D_060FEA2C .. D_060FEF0C)
  light2 GBR_LIGHT2_DIR (12 bytes)
  textab CRC-32 of model_texture_table's first 212 entries, the ones every
         stage has (the face animation picks their pixels)
  draw   each poly_draw_model call made with the player or the palace's
         NiGHTS (player_obj_p2): the model's address, then the top matrix
  gouraud  CRC-32 of the Gouraud colours their draws wrote
  odraw  (draw ticks) zlib of each object obj_run_list ran: its key (the
         spawn slot's index for a stage object, else the handler), the cull
         parity as it started (GBR_CULL_PARITY), then each VDP1 command it
         put in list 0 or 1: the command without CMDLINK and CMDDUMMY, then
         its sort key (z >> 3)
The start snapshot also has the textures as the stage loader leaves them
(see textures()) and loading_frames: how many loading-screen frames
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
LIGHTS = (0x060FEA2C, 0x060FEF0C)
LIGHT2_DIR = 0x060FFE28
MODEL_TEX_TABLE = 0x060ED000
MODEL_TEX_BOOT = 212
PLAYER_OBJ_P2 = 0x060F3068
PLAYER_DRAW = 0x06028904      # func_06028904: the player's light, form and anim step
POLY_DRAW_MODEL = 0x0601F434
GBR = 0x060FFC00
GBR_GOURAUD_PTR = GBR + 0x70
GBR_MTX = GBR + 0x78
OBJ_RUN_JSR = 0x0600D206     # obj_run_list: jsr @r0, the handler
OBJ_RUN_RET = 0x0600D20A
ZSORT_INSERT = ((0x0601F1EC, 0x48), (0x0601F2A6, 0x4A))   # vdp1_zsort_insert, func_0601F2A6; budget
SPAWN_SLOTS = 0x060FD7FC
GBR_CULL_PARITY = GBR + 0x44
GBR_DRAW_PASS = GBR + 0x6E
SPRITE_TEX_TABLE = 0x060EE800
TEX_FRAMES = 0x060F0400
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
        self.draw = []
        self.ranges = []      # [start, end] of each body's Gouraud colours

    def _watched(self, s):
        return s.r[1] in (s.rd(PLAYER_OBJ, 4), s.rd(PLAYER_OBJ_P2, 4))

    def _player_draw(self, s):
        if self._watched(s):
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


class ObjDrawWatch:
    """Hooks that record, on draw ticks, each object's VDP1 commands."""

    def __init__(self, s):
        self.reset()
        s.hooks[OBJ_RUN_JSR] = self._run
        s.hooks[OBJ_RUN_RET] = self._ret
        for pc, budget in ZSORT_INSERT:
            s.hooks[pc] = self._insert(budget)

    def reset(self):
        self.objs = []
        self.cur = None

    def _run(self, s):
        self.cur = None
        if s.rd(GBR_DRAW_PASS, 1) == 1:
            slot = s.rd(s.r[1] - 8, 4)
            key = (slot - SPAWN_SLOTS) // 4 if SPAWN_SLOTS <= slot < SPAWN_SLOTS + 4 * 768 else s.r[0]
            self.cur = (key, s.rd(GBR_CULL_PARITY, 2), [])
            self.objs.append(self.cur)
        return TAP

    def _ret(self, s):
        self.cur = None
        return TAP

    def _insert(self, budget):
        def hook(s):
            left = s.rd(GBR + budget, 2)
            if self.cur is not None and 0 < (left - (left >> 15 << 16)) - 1:
                self.cur[2].append((s.r[3], s.r[6]))
            return TAP
        return hook

    def result(self, s):
        out = bytearray()
        for key, parity, cmds in self.objs:
            out += key.to_bytes(4, "big") + parity.to_bytes(2, "big") + len(cmds).to_bytes(2, "big")
            for addr, z in cmds:
                c = bytearray(s.rd(addr, 32).to_bytes(32, "big"))
                c[2:4] = c[30:32] = b"\0\0"
                out += c + ((z & 0xFFFFFFFF) >> 3 | (0xE0000000 if z & 0x80000000 else 0)).to_bytes(4, "big")
        self.reset()
        return zlib.compress(bytes(out))


def textures(s):
    """CRC-32s of the texture tables and of the colour tables and pixels the
    texture loads put in VDP1 VRAM, up to where tex_load_stage left its
    cursors (GBR+0x35C, +0x360), with the cursors."""
    def crc(data):
        return zlib.crc32(bytes(data)).to_bytes(4, "big")
    pix, clut = s.rd(GBR + 0x35C, 4), s.rd(GBR + 0x360, 4) & 0x7FFFF
    return {"model": crc(_hw(s, MODEL_TEX_TABLE, 768 * 8)), "sprite": crc(_hw(s, SPRITE_TEX_TABLE, 896 * 8)),
            "frames": crc(_hw(s, TEX_FRAMES, 256 * 2)),
            "vram": crc(s.vdp1[0x10000:clut] + s.vdp1[0x19800:pix]) + pix.to_bytes(4, "big") + clut.to_bytes(4, "big")}


def snapshot(s, watch=None, owatch=None):
    pl = s.rd(PLAYER_OBJ, 4)
    cam = s.rd(CAM_OBJ, 4)
    draw = {}
    if watch is not None:
        draw = {"draw": b"".join(watch.draw),
                "gouraud": zlib.crc32(watch.gouraud(s)).to_bytes(4, "big")}
        watch.reset()
    if owatch is not None and owatch.objs:
        draw["odraw"] = owatch.result(s)
    return {
        "lights": zlib.crc32(_hw(s, LIGHTS[0], LIGHTS[1] - LIGHTS[0])).to_bytes(4, "big"),
        "light2": _hw(s, LIGHT2_DIR, 12),
        "textab": zlib.crc32(_hw(s, MODEL_TEX_TABLE, MODEL_TEX_BOOT * 8)).to_bytes(4, "big"),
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
    start["textures"] = textures(s)
    recs = []
    watch = DrawWatch(s)
    owatch = ObjDrawWatch(s)
    s.play(lambda s, t: recs.append(snapshot(s, watch, owatch)), ticks)
    result = (start, recs[:ticks])
    if use_cache:
        os.makedirs(CACHE_DIR, exist_ok=True)
        with open(path + ".tmp", "wb") as f:
            pickle.dump(result, f)
        os.replace(path + ".tmp", path)
    return result
