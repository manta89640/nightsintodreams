#!/usr/bin/env python3
"""The sky's scroll and colours (port/common/sky_scroll.c) against the game.

tools/sh2sys plays each normal stage's demo; every tick the game's camera
(GBR_CAM), the player's x and z and the field flag (GBR+0x6E) go to the C, which
must give the same camera travel (GBR+0x200..0x20C) and NBG0 scroll (the VDP2
shadow's SCXN0/SCYN0) as the game, exactly, the other layers' scroll in the
stages that have them, and the colours three overlays write to the colour RAM
(its shadow at 0x060CA000) each tick: Spring Valley's NBG1 palette, Mystic
Forest's mist, Stick Canyon's storm. The game's sky first runs on the demo's
second tick.
"""
import hashlib
import os
import pickle
import subprocess
import sys
import tempfile
import zlib
from concurrent.futures import ProcessPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))

TICKS = 1100
STAGES = {0: "Alps", 2: "Snow", 4: "Forest", 6: "Ocean", 8: "Rubber", 10: "Magnet"}
GBR = 0x060FFC00
PLAYER_OBJ = 0x060F3064
RBG0_PARAMS = 0x060F68F8      # RBG0's rotation parameters in RAM (Mx at +0x44, My at +0x48)
# The layers each stage's overlay scrolls besides NBG0.
LAYERS = {0: ("nbg1", "rbg0"), 4: ("nbg1",), 10: ("rbg0",)}
# The colour RAM bytes each stage's overlay writes every tick (offset, length).
PALETTES = {0: (0xA00, 0x200), 4: (0xDE0, 0x20), 10: (0x600, 0x200)}
CRAM_SHADOW = 0x060CA000
CACHE_DIR = os.path.join(ROOT, "build", "test_cache")

HARNESS = r"""
#include <stdio.h>
#include <string.h>
#include "sky_scroll.h"
int main(int argc, char **argv)
{
    unsigned stage = (unsigned)atoi(argv[1]);
    unsigned pal_at = (unsigned)atoi(argv[3]), pal_len = (unsigned)atoi(argv[4]);
    static uint8_t prg[0x40000], cram[0x1000];
    FILE *f = fopen(argv[2], "rb");
    uint32_t prg_size = f ? (uint32_t)fread(prg, 1, sizeof prg, f) : 0;
    struct sky_scroll s;
    struct sky_palette pal;
    struct cam_state cam;
    memset(&s, 0, sizeof s);
    memset(&pal, 0, sizeof pal);
    memset(&cam, 0, sizeof cam);
    long x, y, z, sn, cs, p, yw, px, odd, tick, pz;
    while (scanf("%ld %ld %ld %ld %ld %ld %ld %ld %ld %ld %ld", &x, &y, &z, &sn, &cs, &p, &yw, &px, &odd, &tick,
                 &pz) == 11) {
        cam.x = (int32_t)x; cam.y = (int32_t)y; cam.z = (int32_t)z;
        cam.sin_yaw = (int16_t)sn; cam.cos_yaw = (int16_t)cs;
        cam.pitch = (int16_t)p; cam.gbr_yaw = (int16_t)yw;
        /* recorded after the frame's increment */
        sky_scroll_update(&s, &cam, stage, odd != 0, (int32_t)px, (uint32_t)tick - 1);
        sky_palette_update(&pal, cram, stage, prg, prg_size, (uint32_t)tick - 1, s.rbg0_y, (int32_t)px,
                           (int32_t)pz);
        printf("%d %d %d %d %d %d %d %d %d %d ", (int)s.travel_x, (int)s.travel_y, (int)s.pitch_y,
               (int)s.yaw_x, (int)s.nbg0_x, (int)s.nbg0_y, (int)s.nbg1_x, (int)s.nbg1_y,
               (int)s.rbg0_x, (int)s.rbg0_y);
        for (unsigned i = 0; i < pal_len; i++)
            printf("%02x", cram[pal_at + i]);
        printf("-\n");
    }
    return 0;
}
"""


def s32(v):
    return v - (1 << 32) if v & 0x80000000 else v


def s16(v):
    return v - (1 << 16) if v & 0x8000 else v


def _key(stage):
    h = hashlib.sha1()
    h.update(open(os.path.join(ROOT, "extracted", "usa", "files", "0NIGHTS"), "rb").read())
    h.update(open(os.path.join(ROOT, "extracted", "usa", "prs", "DEMO%02d.BIN" % stage), "rb").read())
    h.update(open(os.path.join(ROOT, "extracted", "usa", "prs", "PRG%dP.BIN" % (stage // 2 + 1)), "rb").read())
    sysdir = os.path.join(ROOT, "tools", "sh2sys")
    for name in sorted(os.listdir(sysdir)):
        if name.endswith(".py"):
            h.update(open(os.path.join(sysdir, name), "rb").read())
    h.update(open(os.path.abspath(__file__), "rb").read())
    h.update(b"%d %d" % (stage, TICKS))
    return h.hexdigest()[:16]


def record(stage):
    """Per tick: camera and player inputs, then the game's six outputs."""
    path = os.path.join(CACHE_DIR, "sky%02d_%d_%s.pkl" % (stage, TICKS, _key(stage)))
    if os.path.exists(path):
        with open(path, "rb") as f:
            return pickle.load(f)
    from sh2sys.stage import StageSys
    s = StageSys(stage)
    recs = []

    def on_tick(s, t):
        l = lambda a: s32(s.rd(a, 4))  # noqa: E731
        w = lambda a: s16(s.rd(a, 2))  # noqa: E731
        pl = s.rd(PLAYER_OBJ, 4)
        inputs = (l(GBR + 0xA0), l(GBR + 0xA4), l(GBR + 0xA8), w(GBR + 0xAC), w(GBR + 0xB0),
                  w(GBR + 0xC0), w(GBR + 0xC2), l(pl + 48) if pl else 0, s.rd(GBR + 0x6E, 1),
                  s.rd(GBR + 0x0C, 4), l(pl + 56) if pl else 0)
        at, n = PALETTES.get(stage, (0, 0))
        o = CRAM_SHADOW - 0x06000000 + at
        colours = zlib.crc32(bytes(s.hwram[o:o + n]))
        outputs = (tuple(l(GBR + 0x200 + 4 * i) for i in range(4)) + (l(GBR + 0x150), l(GBR + 0x154))
                   + (l(GBR + 0x160), l(GBR + 0x164), l(RBG0_PARAMS + 0x44), l(RBG0_PARAMS + 0x48), colours))
        recs.append((inputs, outputs))
    s.play(on_tick, TICKS)
    os.makedirs(CACHE_DIR, exist_ok=True)
    with open(path + ".tmp", "wb") as f:
        pickle.dump(recs, f)
    os.replace(path + ".tmp", path)
    return recs


NAMES = ("travel_x", "travel_y", "pitch_y", "yaw_x", "nbg0_x", "nbg0_y",
         "nbg1_x", "nbg1_y", "rbg0_x", "rbg0_y")


def compared(stage):
    """The outputs the stage's overlay writes."""
    used = LAYERS.get(stage, ())
    return [k for k, n in enumerate(NAMES) if k < 6 or n[:4] in used]


def main():
    with tempfile.TemporaryDirectory() as tmp:
        src = os.path.join(tmp, "sky.c")
        exe = os.path.join(tmp, "sky")
        with open(src, "w") as f:
            f.write("#include <stdlib.h>\n" + HARNESS)
        common = os.path.join(ROOT, "port", "common")
        subprocess.check_call(["cc", "-std=c11", "-O1", "-Wall", "-I", common, src,
                               os.path.join(common, "sky_scroll.c"), "-o", exe])
        with ProcessPoolExecutor() as pool:
            traces = dict(zip(STAGES, pool.map(record, STAGES)))
        ok = True
        for stage, name in STAGES.items():
            recs = traces[stage]
            if recs[0][1][:6] != (0,) * 6:
                print("test_sky_port: %s: the game's sky ran on tick 0" % name)
                ok = False
                continue
            feed = "".join(" ".join(map(str, i)) + "\n" for i, _ in recs[1:])
            at, n = PALETTES.get(stage, (0, 0))
            prg = os.path.join(ROOT, "extracted", "usa", "prs", "PRG%dP.BIN" % (stage // 2 + 1))
            out = subprocess.run([exe, str(stage), prg, str(at), str(n)], input=feed, capture_output=True,
                                 text=True, check=True).stdout.splitlines()
            bad = None
            keys = compared(stage)
            for t, ((_, game), line) in enumerate(zip(recs[1:], out), 1):
                fields = line.split()
                c = tuple(int(v) for v in fields[:10])
                if n and zlib.crc32(bytes.fromhex(fields[10][:-1])) != game[10]:
                    bad = "tick %d: the colours differ" % t
                    break
                if any(c[k] != game[k] for k in keys):
                    k = next(k for k in keys if c[k] != game[k])
                    bad = "tick %d %s: game %08x, C %08x" % (t, NAMES[k], game[k] & 0xFFFFFFFF,
                                                             c[k] & 0xFFFFFFFF)
                    break
            if bad:
                print("test_sky_port: %s: FAIL at %s" % (name, bad))
                ok = False
            else:
                print("test_sky_port: %s: %d ticks exact%s" % (name, len(recs) - 1, ", colours too" if n else ""))
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
