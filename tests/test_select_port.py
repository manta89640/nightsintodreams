#!/usr/bin/env python3
"""The dream select (port/common/select.c) against the game, picture by picture:
the colour offset, the words, colours and registers of the scroll screens, the
sprites' textures, the VDP1 commands with their order, and the sounds asked for.

Every ported dream is open, as in the port. The children start their standing
over on the first picture, in both, for the title has had them stand a while.
"""
import glob
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
from front_sys import FrontSys, GBR, TAP      # noqa: E402
import test_front_port as front          # noqa: E402

COMMON = os.path.join(ROOT, "port", "common")
START, LEFT, RIGHT, B = 0x80, 4, 8, 0x10
CHOOSING, OPEN_LIST, STAGES = 0x060C0460, 0x060C084C, 0x060C0844
PLACES_OPEN = 0b11100111                 # all but Twin Seeds, which isn't ported
TEXTURES = 0x060C1184
PLAYERS, CAMERA = (0x060F3064, 0x060F3068), 0x060F30A4
STANDING = (0xC3, 0xB1)
POSE_BYTES = 208
SEQ_START = 0x0600E4C4
LIGHTS_SETTLED = 20
DONE = 3                                 # enum select_state

HARNESS = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "platform/platform.h"
#include "select.h"
#include "sfx.h"

/* What the linked-in rest of port/common asks of the platform, and this screen doesn't. */
long plat_file_read(const char *path, void *buf, size_t size) { (void)path; (void)buf; (void)size; return -1; }
long plat_file_size(const char *path) { (void)path; return -1; }
void plat_log(const char *format, ...) { (void)format; }

static uint8_t vram[FRONT_VRAM_SIZE], vdp1[0x80000];
static uint8_t *load(const char *dir, const char *name, uint32_t *size)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/prs/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(path, sizeof path, "%s/files/%s", dir, name);
        f = fopen(path, "rb");
    }
    uint8_t *p = malloc(0x100000);
    *size = f ? (uint32_t)fread(p, 1, 0x100000, f) : 0;
    if (f) fclose(f);
    return p;
}
static void dump(const void *p, size_t n) { fwrite(p, 1, n, stdout); }
static unsigned played;
static void play(void *user, unsigned ctl, unsigned bank, unsigned song)
{
    (void)user;
    played = 1u << 24 | ctl << 16 | bank << 8 | song;
}
static void stop(void *user, unsigned ctl) { (void)user; (void)ctl; }
static void shift(void *user, unsigned ctl, unsigned v) { (void)user; (void)ctl; (void)v; }

int main(int argc, char **argv)
{
    static struct select s;
    static struct vdp1_cmd cmds[SELECT_CMDS];
    struct gmem mem = { 0 };
    struct select_files f = { .mem = &mem };
    const struct sfx_sink sink = { .play = play, .stop = stop, .transpose = shift, .pan = shift };
    struct select_record record = { .name = "NIGHTS  " };
    uint32_t n;
    uint8_t *p = load(argv[1], "0NIGHTS", &n);
    gmem_add(&mem, 0x06004000, p, n);
    p = load(argv[1], "SEL.BIN", &n);
    gmem_add(&mem, 0x060C0000, p, n);
    p = load(argv[1], "PLTEX.BIN", &n);
    gmem_add(&mem, 0x00280000, p, n);
    f.plmot = load(argv[1], "PLMOT.BIN", &f.plmot_size);
    f.backdrop = load(argv[1], "SELECT_S.BIN", &f.backdrop_size);
    f.pictures = load(argv[1], "SELECT.BIN", &f.pictures_size);
    record.place = (int8_t)atoi(argv[3]);
    for (int i = 4; i < argc; i++)
        record.best[i - 4] = (uint32_t)atoi(argv[i]);
    sfx_route(&sink);
    if (!select_start(&s, &f, vram, vdp1, (uint8_t)atoi(argv[2]), &record)) {
        fprintf(stderr, "select_start failed\n");
        return 1;
    }
    unsigned pad, before = 0, pressed = 0;
    while (scanf("%x", &pad) == 1) {
        played = 0;
        select_tick(&s, (uint16_t)before, 0, false);
        pressed = pad & ~before;
        select_tick(&s, (uint16_t)pad, (uint16_t)pressed, true);
        before = pad;
        unsigned count = select_draw(&s, cmds, SELECT_CMDS);
        int32_t head[5] = { s.state, s.fade.shown, (int32_t)played, (int32_t)count, s.stage };
        dump(head, sizeof head);
        dump(vram, FRONT_VRAM_SIZE);
        dump(s.bg.cram, FRONT_CRAM_SIZE);
        dump(s.bg.regs, FRONT_REGS_SIZE);
        dump(vdp1, 0x80000);
        for (unsigned i = 0; i < count; i++)
            dump(&cmds[i], 30);
        fflush(stdout);
    }
    return 0;
}
"""


def build(tmp):
    src, exe = os.path.join(tmp, "h.c"), os.path.join(tmp, "h")
    with open(src, "w") as f:
        f.write(HARNESS)
    subprocess.run(["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror", f"-I{COMMON}", f"-I{ROOT}/port", src] +
                   sorted(glob.glob(os.path.join(COMMON, "*.c"))) + ["-o", exe], check=True)
    return exe


def open_places(s):
    """Before each of the main handler's ticks; the first time, on the save's last dream, open or not."""
    if s.first_place is not None:
        s.wr(s.r[1] + 20, 2, s.first_place)
        s.first_place = None
    for k in range(8):
        s.wr(OPEN_LIST + k, 1, s.rd(STAGES + k, 1) if PLACES_OPEN >> k & 1 else 0xFF)
    return TAP


def reach_select(place, best):
    """The game as the select has just been loaded, with a save's last dream and scores."""
    s = FrontSys()
    slot = 0x002FF100 + 0x528
    for i, score in enumerate(best):
        s.wr(slot + 32 + 4 * i, 4, score)
    for i in range(200):
        s.step(START if 90 <= i < 93 else 0)
        if "SEL.PRS" in str(s.loaded):
            break
    for k, player in enumerate(PLAYERS):
        body = s.rd(player, 4)
        moves, pose = s.rd(body + 8, 4), s.rd(body + 16, 4)
        s.wr(moves + 11, 1, 0)
        s.wr(moves + 22, 2, STANDING[k])
        s.wr(moves + 24, 2, 0xFFFF)
        s.wr(moves + 26, 2, 0)
        for at in range(0, POSE_BYTES, 4):
            s.wr(pose + at, 4, 0)
    s.first_place = place
    s.hooks[CHOOSING] = open_places
    s.wr(s.rd(CAMERA, 4) + 24, 2, 0x9D00)
    s.wr(GBR + 0xC2, 2, 0x9D00)
    return s


# The parts of the memories this screen fills (the title's leftovers are under the rest).
SEEN = {"vram": ((0x51000, 0x51D00), (0x58000, 0x58800), (0x5C000, 0x5CE00), (0x60000, 0x6E200), (0x70000, 0x7BA00)),
        "cram": ((0x100, 0x1A0), (0x200, 0x1000)), "regs": ((0x20, 0x22), (0x28, 0x36), (0x3A, 0x4C), (0x70, 0x98), (0xE0, 0xEE), (0xF0, 0xFC)),
        "shading": ((0xC008, 0xD9A0),)}
MEMORIES = {"vram": 0x05E00000, "cram": 0x060CA000, "regs": GBR + 0xE0, "textures": 0x05C00000, "shading": 0x05C00000}


def textures(s):
    """Where each of the sprites' textures is in VDP1's memory."""
    out = []
    for i in range(42):
        at, w, h = s.rd(TEXTURES + 4 * i, 2), s.rd(TEXTURES + 4 * i + 2, 1), s.rd(TEXTURES + 4 * i + 3, 1)
        out.append((0x50000 + at * 8, 0x50000 + at * 8 + w * h * (8 if i < 31 else 4)))
    return out


def shape(cmd):
    """What counts of a command: a normal sprite has no corners after its first,
    and a polygon no texture."""
    kind = cmd[0] & 15
    return cmd[:7] if kind == 0 else cmd[:3] + cmd[5:13] if kind == 4 else cmd[:13]


def run(exe, name, pads, place=0, best=(0,) * 8):
    s = reach_select(place, best)
    sounds = []
    s.hooks[SEQ_START] = lambda m: sounds.append(1 << 24 | m.r[4] << 16 | m.r[5] << 8 | m.r[6])
    port = subprocess.Popen([exe, front.DISC, str(PLACES_OPEN), str(place), *map(str, best)],
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    wrong, drawn, pictures = [], 0, 0
    seen = {**SEEN, "textures": textures(s)}
    for i, pad in enumerate(pads):
        del sounds[:]
        s.step(pad)
        port.stdin.write(b"%x\n" % pad)
        port.stdin.flush()
        head = port.stdout.read(20)
        if len(head) < 20:
            wrong.append(f"picture {i}: the port stopped")
            break
        state, fade, sound, count, stage = (int.from_bytes(head[k:k + 4], "little", signed=True) for k in range(0, 20, 4))
        parts = {"vram": port.stdout.read(0x80000), "cram": port.stdout.read(0x1000), "regs": port.stdout.read(0x120)}
        parts["textures"] = parts["shading"] = port.stdout.read(0x80000)
        raw = port.stdout.read(30 * count)
        ours = [tuple(int.from_bytes(raw[c * 30 + 2 * k:c * 30 + 2 * k + 2], "little") for k in range(15))
                for c in range(count)]
        ours = [(w[0], *w[2:15]) for w in ours]
        pictures += 1
        if state == DONE:
            want = s.rd(GBR + 21, 1) if stage >= 0 else -1
            if want != stage or (stage < 0) != (s.mode == 2):
                wrong.append(f"picture {i}: the port goes to {stage}, the game to {want} in mode {s.mode}")
            break
        for part, ranges in seen.items():
            if part == "shading" and i < LIGHTS_SETTLED:
                continue
            for start, end in ranges:
                game, own = front.memory(s, MEMORIES[part] + start, end - start), parts[part][start:end]
                if part == "cram":           # the top bit is no colour
                    game, own = (bytes(b & (0xFF if k & 1 else 0x7F) for k, b in enumerate(x)) for x in (game, own))
                if game != own:
                    bad = [k for k in range(end - start) if game[k] != own[k]]
                    wrong.append(f"picture {i}: {part} differs at {len(bad)} bytes, {[hex(start + k) for k in bad[:4]]}: "
                                 f"{bytes(game[k] for k in bad[:4]).hex()} here {bytes(own[k] for k in bad[:4]).hex()}")
        want = int.from_bytes(front.memory(s, front.COLOUR_OFFSET, 2), "big", signed=True)
        if want != fade:
            wrong.append(f"picture {i}: colour offset {want}, here {fade}")
        if (sounds[-1] if sounds else 0) != sound:
            wrong.append(f"picture {i}: sound {[hex(x) for x in sounds]}, here {sound:#x}")
        theirs = [(w[0], *w[2:15]) for w in front.commands(s)]
        cut = [[shape(c) for c in x] for x in (theirs, ours)]
        drawn += len(theirs)
        if cut[0] != cut[1]:
            wrong.append(f"picture {i}: {len(theirs)} commands, here {len(ours)}; first different "
                         f"{next(((k, a, b) for k, (a, b) in enumerate(zip(*cut)) if a != b), None)}")
        if len(wrong) > 12:
            break
    port.stdin.close()
    port.kill()
    port.wait()
    return not wrong, [f"{'FAIL' if wrong else 'PASS'} {name}: {pictures} pictures, {drawn} commands"] + \
        ["    " + w for w in wrong[:12]]


SCENES = {
    "nobody there": ([0] * 130,),
    "right and choose, Claris": ([0] * 34 + [RIGHT] * 2 + [0] * 12 + [START] * 40, 0, (0, 30000, 70000, 0, 5000, 0, 0, 0)),
    "left into Elliot's dreams and choose": ([0] * 34 + [LEFT] * 45 + [0] * 10 + [START] * 40, 0),
    "back to the title": ([0] * 40 + [B] * 2 + [0] * 80, 6),
}


def main():
    names = [n for n in SCENES if len(sys.argv) < 2 or n in sys.argv[1:]]
    ok = True
    with tempfile.TemporaryDirectory() as tmp:
        exe = build(tmp)
        for name in names:
            good, lines = run(exe, name, *SCENES[name])
            print("\n".join(lines))
            ok &= good
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
