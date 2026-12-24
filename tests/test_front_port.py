#!/usr/bin/env python3
"""The front end (port/common/title.c) against the game, picture by picture.

tools/sh2sys runs the game's own main loop from the title on (tests/front_sys.py)
with the same buttons as the C. After every picture these must be the same: the
colour offset (the fade), the scroll screens' memory, colours and registers, the
sprites' textures, and the VDP1 commands with their order.
"""
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
from front_sys import FrontSys, GBR      # noqa: E402

COMMON = os.path.join(ROOT, "port", "common")
DISC = os.path.join(ROOT, "extracted", "usa")
CMD_LIST = 0x060DC000
COLOUR_OFFSET = GBR + 0x1F4
CRAM_SHADOW, REG_SHADOW = 0x060CA000, GBR + 0xE0
VDP2_VRAM = 0x05E00000
SEED = 0x06045668
START = 0x80
TO_SELECT, SCALED = 1, 1
DONE = 3               # enum title_state

HARNESS = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "title.h"
#include "sfx.h"

static uint8_t vram[FRONT_VRAM_SIZE], vdp1[0x80000];

static uint8_t *load(const char *dir, const char *name, size_t *size)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/prs/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) {                    /* one that isn't packed on the disc */
        snprintf(path, sizeof path, "%s/files/%s", dir, name);
        f = fopen(path, "rb");
    }
    uint8_t *p = malloc(0x100000);
    *size = f ? fread(p, 1, 0x100000, f) : 0;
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

/* seed on the command line; a pad a picture on stdin. Each picture: the state, fade, sound and
 * number of commands as 32-bit numbers, the memories, the commands. */
int main(int argc, char **argv)
{
    static struct title t;
    static struct vdp1_cmd cmds[512];
    struct gmem mem = { 0 };
    const struct sfx_sink sink = { .play = play, .stop = stop, .transpose = shift, .pan = shift };
    size_t n;
    uint8_t *p = load(argv[1], "0NIGHTS", &n);
    gmem_add(&mem, 0x06004000, p, (uint32_t)n);
    p = load(argv[1], "TITLE.BIN", &n);
    gmem_add(&mem, 0x00200000, p, (uint32_t)n);
    p = load(argv[1], "PLTEX.BIN", &n);
    gmem_add(&mem, 0x00280000, p, (uint32_t)n);
    uint32_t seed = (uint32_t)strtoul(argv[2], NULL, 0);
    (void)argc;
    sfx_route(&sink);
    if (!title_start(&t, &mem, vram, vdp1, &seed)) {
        fprintf(stderr, "title_start failed\n");
        return 1;
    }
    unsigned pad, before = 0;
    while (scanf("%x", &pad) == 1) {
        played = 0;
        title_tick(&t, 0, false);
        title_tick(&t, (uint16_t)(pad & ~before), true);     /* the vblank between them reads the pad */
        unsigned count = title_draw(&t, cmds, 512);
        before = pad;
        int32_t head[4] = { t.state, t.fade.shown, (int32_t)played, (int32_t)count };
        dump(head, sizeof head);
        dump(t.bg.vram, FRONT_VRAM_SIZE);
        dump(t.bg.cram, FRONT_CRAM_SIZE);
        dump(t.bg.regs, FRONT_REGS_SIZE);
        dump(vdp1 + 0x18000, 0x700);
        dump(vdp1 + 0x50000, 0x600);
        for (unsigned i = 0; i < count; i++)
            dump(&cmds[i], 28);
        fflush(stdout);
    }
    return 0;
}
"""


def commands(s):
    """The VDP1 commands that draw, in drawing order."""
    at, out = 0, []
    for _ in range(4000):
        w = [s.rd(CMD_LIST + at + 2 * k, 2) for k in range(16)]
        if w[0] & 0x8000:
            break
        jump = w[0] >> 12 & 7
        if not jump & 4 and w[0] & 15 < 8:
            out.append(tuple(w))
        at = w[1] * 8 if jump & 3 == 1 else at + 32
    return out


def build(tmp):
    src, exe = os.path.join(tmp, "h.c"), os.path.join(tmp, "h")
    with open(src, "w") as f:
        f.write(HARNESS)
    subprocess.run(["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror", f"-I{COMMON}", f"-I{ROOT}/port", src] +
                   [os.path.join(COMMON, n) for n in ("title.c", "front_bg.c", "front_gfx.c", "sfx.c")] +
                   ["-o", exe], check=True)
    return exe


def memory(s, base, size):
    buf, at = s._resolve_ram(base)
    return bytes(buf[at:at + size])


# What the front end's screens never show: the debug text's font and colours, and
# the tables and registers of the line windows and the rotating screen.
UNSEEN = {"vram": ((0x50400, 0x51000), (0x5E000, 0x5E1C0), (0x5EE00, 0x5F400)), "cram": ((0, 0x20),),
          "regs": ((0, 2), (0xC0, 0xD0), (0xD8, 0xE0), (0x114, 0x11A))}


def seen(part, data):
    data = bytearray(data)
    for start, end in UNSEEN.get(part, ()):
        data[start:end] = bytes(end - start)
    return bytes(data)


def run_title(exe, name, pads):
    s = FrontSys()
    s.step()                             # mode 2 sets the title up
    seed = s.rd(SEED, 4)
    port = subprocess.Popen([exe, DISC, hex(seed)], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    wrong, drawn, pictures = [], 0, 0
    for i, pad in enumerate(pads):
        if s.mode != 3:
            break
        s.step(pad)
        port.stdin.write(b"%x\n" % pad)
        port.stdin.flush()
        head = port.stdout.read(16)
        if len(head) < 16:
            wrong.append(f"picture {i}: the port stopped")
            break
        state, fade, sound, count = (int.from_bytes(head[k:k + 4], "little", signed=True) for k in range(0, 16, 4))
        parts = {"vram": port.stdout.read(0x80000), "cram": port.stdout.read(0x1000), "regs": port.stdout.read(0x120),
                 "clut": port.stdout.read(0x700), "textures": port.stdout.read(0x600)}
        raw = port.stdout.read(28 * count)
        own = [tuple(int.from_bytes(raw[c * 28 + 2 * k:c * 28 + 2 * k + 2], "little") for k in range(14))
               for c in range(count)]
        pictures += 1
        over = s.mode != 3 or "SEL.PRS" in str(s.loaded)
        if over or state == DONE:
            if not (over and state == DONE):
                wrong.append(f"picture {i}: the game {'has' if over else 'has not'} left the title, "
                             f"the port is in state {state}")
            break
        game = {"vram": memory(s, VDP2_VRAM, 0x80000), "cram": memory(s, CRAM_SHADOW, 0x1000),
                "regs": memory(s, REG_SHADOW, 0x120), "clut": memory(s, 0x05C18000, 0x700),
                "textures": memory(s, 0x05C50000, 0x600)}
        for part, data in game.items():
            data, parts[part] = seen(part, data), seen(part, parts[part])
            if data != parts[part]:
                bad = [k for k in range(len(data)) if data[k] != parts[part][k]]
                wrong.append(f"picture {i}: {part} differs at {len(bad)} bytes, first {bad[0]:#x}: "
                             f"{data[bad[0]]:02x} here {parts[part][bad[0]]:02x}")
        want = int.from_bytes(memory(s, COLOUR_OFFSET, 2), "big", signed=True)
        if want != fade:
            wrong.append(f"picture {i}: colour offset {want}, here {fade}")
        theirs = [(w[0], *w[2:14]) for w in commands(s)]
        if state == TO_SELECT:       # the dream select's sphere is there already, a dot behind the picture
            theirs = [c for c in theirs if c[0] & 15 != SCALED]
        ours = [(w[0], *w[2:14]) for w in own]
        # A normal sprite's other corners are never written, and hold old commands.
        cut = [[c[:7] for c in x] for x in (theirs, ours)]
        drawn += len(theirs)
        if cut[0] != cut[1]:
            wrong.append(f"picture {i}: {len(theirs)} commands, here {len(ours)}; first different "
                         f"{next(((a, b) for a, b in zip(*cut) if a != b), None)}")
        if len(wrong) > 12:
            break
    port.stdin.close()
    port.kill()
    port.wait()
    print(f"{'FAIL' if wrong else 'PASS'} {name}: {pictures} pictures, {drawn} sprites")
    for w in wrong[:12]:
        print("   ", w)
    return not wrong


def main():
    with tempfile.TemporaryDirectory() as tmp:
        exe = build(tmp)
        ok = run_title(exe, "title, nobody there", [0] * 540)
        ok &= run_title(exe, "title, start pressed", [0] * 90 + [START] * 3 + [0] * 60)
        ok &= run_title(exe, "title, start too early", [0] * 5 + [START] * 2 + [0] * 60 + [START] * 60)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
