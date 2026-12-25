#!/usr/bin/env python3
"""The screens after a dream against the game's: "Night Over" (port/common/night_over.c)
picture by picture, and the table of best scores (port/common/scores.c), its entries and
its pattern names on each page. tools/sh2sys runs the game (tests/front_sys.py).

    python3 tests/test_scores_port.py [part of a scene's name]
"""
import os
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
from front_sys import FrontSys, GBR      # noqa: E402
from test_front_port import CRAM_SHADOW, DISC, REG_SHADOW, VDP2_VRAM, commands, memory   # noqa: E402

COMMON = os.path.join(ROOT, "port", "common")
BOSS_STAGE, LINK, RANK = GBR + 0x19, GBR + 0x1A, GBR + 0x1B
TOTAL, MARES, COLOUR_OFFSET = GBR + 0x290, GBR + 0x298, GBR + 0x1F4
DEMO_CLOCK = 0x060D9074          # negative: the table is over the demo
SAVE, PLACE = 0x060CB014, 0x0604711C
SPRITE_TABLE, WORDS_ENTRY = 0x060EE800, 53
NIGHT_OVER, LOAD, HINT = 6, 13, 18
A, START, B = 0x40, 0x80, 0x10

HARNESS = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "night_over.h"
#include "scores.h"

static uint8_t vram[FRONT_VRAM_SIZE], vdp1[0x80000];

static void add(struct gmem *m, uint32_t base, const char *dir, const char *name)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/prs/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) {                    /* one that isn't packed on the disc */
        snprintf(path, sizeof path, "%s/files/%s", dir, name);
        f = fopen(path, "rb");
    }
    uint8_t *p = malloc(0x100000);
    gmem_add(m, base, p, f ? (uint32_t)fread(p, 1, 0x100000, f) : 0);
    if (f) fclose(f);
}
static void dump(const void *p, size_t n) { fwrite(p, 1, n, stdout); }

static int night_over(const struct gmem *mem)
{
    static struct night_over n;
    if (!night_over_start(&n, mem, vram, vdp1)) return 1;
    unsigned pad, before = 0;
    while (scanf("%x", &pad) == 1) {
        struct vdp1_cmd c = { 0 };
        night_over_tick(&n, (uint16_t)(pad & ~before));
        before = pad;
        int32_t head[3] = { n.done, n.fade.shown, (int32_t)night_over_draw(&n, &c) };
        dump(head, sizeof head);
        dump(&c, 28);
        dump(vram, sizeof vram); dump(n.bg.cram, FRONT_CRAM_SIZE); dump(n.bg.regs, FRONT_REGS_SIZE);
        dump(vdp1 + NIGHT_OVER_SRCA * 8, 7072);
        fflush(stdout);
    }
    return 0;
}

/* dream boss times link total and the four mares' points */
static int scores(const struct gmem *mem, char **a)
{
    static struct score_table t;
    static score_map map;
    static const char names[SCORE_SLOTS][SCORE_NAME] = { "NIGHTS  " };
    unsigned v[9];
    for (int i = 0; i < 9; i++) v[i] = (unsigned)strtol(a[i], NULL, 0);
    struct score_entry e = { .boss = (int8_t)v[1], .times = (uint8_t)v[2], .link = (uint8_t)v[3], .total = v[4],
                             .mare = { v[5], v[6], v[7], v[8] } };
    if (!scores_reset(&t, mem)) return 1;
    struct score_view view = { .table = &t, .own = &e, .dream = v[0], .place = scores_add(&t, v[0], &e), .names = names };
    int32_t place = view.place;
    dump(&place, 4);
    for (int d = 0; d < SCORE_DREAMS; d++)
        for (int i = 0; i < SCORE_PLACES; i++) {
            const struct score_entry *b = &t.best[d][i];
            uint32_t w[9] = { b->who, (uint32_t)b->boss & 255, b->times, b->link, b->total, b->mare[0], b->mare[1], b->mare[2], b->mare[3] };
            dump(w, sizeof w);
        }
    for (int p = SCORE_TOTALS; p <= SCORE_HIDDEN; p++) {
        scores_write(map, mem, &view, (enum score_page)p);
        dump(map, sizeof map);
    }
    /* each cell a page shows: its dots and colours */
    for (int p = SCORE_TOTALS; p <= SCORE_HIDDEN; p++) {
        scores_write(map, mem, &view, (enum score_page)p);
        for (int i = 0; i < SCORE_ROWS * SCORE_MAP_W; i++) {
            uint16_t name = map[i / SCORE_MAP_W][i % SCORE_MAP_W];
            if (!name) continue;
            const uint8_t *cell = score_cell(mem, name), *colours = score_colours(mem, name);
            if (!cell || !colours) return 2;
            dump(&name, 2); dump(cell, 32); dump(colours, 32);
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    struct gmem mem = { 0 };
    (void)argc;
    add(&mem, 0x06004000, argv[1], "0NIGHTS");
    add(&mem, 0x00280000, argv[1], "PLTEX.BIN");
    add(&mem, 0x00200000, argv[1], "OVER.BIN");
    return strcmp(argv[2], "over") == 0 ? night_over(&mem) : scores(&mem, argv + 3);
}
"""


def build(tmp):
    src, exe = os.path.join(tmp, "h.c"), os.path.join(tmp, "h")
    with open(src, "w") as f:
        f.write(HARNESS)
    subprocess.run(["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror", f"-I{COMMON}", f"-I{ROOT}/port", src] +
                   [os.path.join(COMMON, n) for n in ("night_over.c", "scores.c", "front_bg.c", "front_gfx.c", "mtx.c")] +
                   ["-o", exe], check=True)
    return exe


def demo(dream, values=None):
    """The game with a dream's demo loaded, the table over it, after a dream with these results."""
    s = FrontSys()
    for _ in range(3):
        s.step()
    boss, times, link, total, *mares = values or (-1, 0, 0, 0, 0, 0, 0, 0)
    s.wr(DEMO_CLOCK, 2, 0xFFFF)
    s.wr(DEMO_CLOCK + 8, 1, 2 * dream)
    s.wr(GBR, 1, LOAD)
    s.step()
    # loading clears the points, and the table reads them as the first tick begins
    s.wr(TOTAL, 4, total)
    for i, m in enumerate(mares):
        s.wr(MARES + 4 * i, 4, m)
    s.wr(BOSS_STAGE, 1, (2 * boss + 1) & 0xFF)
    s.wr(LINK, 1, link)
    s.wr(RANK, 1, times)
    return s


def run_over(exe, pads):
    s = demo(0)
    s.wr(GBR + 0x6B, 1, 0xFF)        # a dream that was played, not a demo
    s.wr(GBR, 1, NIGHT_OVER)
    s.step()
    # A demo has fewer sprites than a dream, so the words come three places too early.
    first = next(i for i in range(200) if s.rd(SPRITE_TABLE + 8 * i + 2, 2) == 0x1A44)
    for k in range(0, 8, 4):
        s.wr(SPRITE_TABLE + 8 * WORDS_ENTRY + k, 4, s.rd(SPRITE_TABLE + 8 * first + k, 4))
    before = 0                       # the game reads the pad after this tick has used it
    port = subprocess.Popen([exe, DISC, "over"], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    wrong, i = [], 0
    for i, pad in enumerate(pads):
        s.step(pad)
        port.stdin.write(b"%x\n" % before)
        before = pad
        port.stdin.flush()
        head = port.stdout.read(12)
        if len(head) < 12:
            return [f"picture {i}: the port stopped"], i
        done, fade, n = struct.unpack("<3i", head)
        own = struct.unpack("<14H", port.stdout.read(28))
        parts = [port.stdout.read(k) for k in (0x80000, 0x1000, 0x120, 7072)]
        if done or s.mode == HINT:
            if not (done and s.mode == HINT):
                wrong.append(f"picture {i}: the game is in mode {s.mode}, the port {'is' if done else 'is not'} done")
            break
        want = int.from_bytes(memory(s, COLOUR_OFFSET, 2), "big", signed=True)
        if want != fade:
            wrong.append(f"picture {i}: colour offset {want}, here {fade}")
        theirs = [w for w in commands(s) if w[0] & 15 < 4]
        cut = [(w[0], *w[2:4], *w[5:14]) for w in theirs]
        ours = [(own[0], *own[2:4], *own[5:14])] if n else []
        if cut != ours:
            wrong.append(f"picture {i}: {cut}, here {ours}")
        if theirs and memory(s, 0x05C00000 + theirs[0][4] * 8, 7072) != parts[3]:
            wrong.append(f"picture {i}: the words' dots")
        used = (("sky", VDP2_VRAM, 0, 0, 0x7C00), ("map", VDP2_VRAM, 0, 0x58000, 0x58800),
                ("colours", CRAM_SHADOW, 1, 0x800, 0xA00), ("words' colours", CRAM_SHADOW, 1, 0x200, 0x220),
                ("registers", REG_SHADOW, 2, 2, 0x114), ("offset B", REG_SHADOW, 2, 0x11A, 0x120))
        for name, base, part, start, end in used:
            a, b = memory(s, base + start, end - start), parts[part][start:end]
            if a != b:
                k = next(k for k in range(len(a)) if a[k] != b[k])
                wrong.append(f"picture {i}: {name} at {start + k:#x}: {a[k]:02x}, here {b[k]:02x}")
        if len(wrong) > 8:
            break
    port.kill()
    port.wait()
    return wrong, f"{i} pictures"


def run_scores(exe, dream, *values):
    s = demo(dream, values)
    out = subprocess.run([exe, DISC, "scores", str(dream), *map(str, values)], stdout=subprocess.PIPE, check=True).stdout
    wrong, at = [], 4 + 40 * 36
    pages = []
    for _ in range(3):
        pages.append(struct.unpack("<1792H", out[at:at + 3584]))
        at += 3584
    # The game's: the totals; A, the mares; B, neither.
    for i, (name, pad) in enumerate((("totals", 0), ("mares", A), ("hidden", B))):
        s.step(0)
        s.step(pad)
        for _ in range(3):
            s.step(0)
        theirs = struct.unpack(">1792H", memory(s, VDP2_VRAM + 0x5C000, 3584))
        bad = [k for k in range(1792) if theirs[k] != pages[i][k]]
        if bad:
            k = bad[0]
            wrong.append(f"{name}: {len(bad)} cells, first ({k % 64}, {k // 64}): {theirs[k]:04x}, here {pages[i][k]:04x}")
        elif not any(theirs):
            wrong.append(f"{name}: nothing there")
    place = struct.unpack("<i", out[:4])[0]
    want = int.from_bytes(memory(s, PLACE, 1), "big", signed=True)
    if place != want:
        wrong.append(f"place {want}, here {place}")
    best = s.rd(SAVE, 4) + 0x100
    for n in range(40):
        own = struct.unpack("<9I", out[4 + 36 * n:40 + 36 * n])
        theirs = struct.unpack(">4B5I", memory(s, best + 24 * n, 24))
        if own != theirs:
            wrong.append(f"dream {n // 5}, place {n % 5}: {theirs}, here {own}")
    cells = 0
    for at in range(at, len(out), 66):
        name = struct.unpack("<H", out[at:at + 2])[0]
        dots, colours = out[at + 2:at + 34], out[at + 34:at + 66]
        cells += 1
        if memory(s, VDP2_VRAM + 0x50000 + 32 * (name & 0x3FF), 32) != dots:
            wrong.append(f"cell {name:04x}: its dots")
        if memory(s, CRAM_SHADOW + 32 * (name >> 12), 32)[2:] != colours[2:]:
            wrong.append(f"cell {name:04x}: its colours")
    return wrong, f"place {place}, {cells} cells"


SCENES = {
    "night over, nobody there": lambda exe: run_over(exe, [0] * 440),
    "night over, a button": lambda exe: run_over(exe, [0] * 100 + [START] + [0] * 135),
    "scores, first": lambda exe: run_scores(exe, 0, 0, 14, 23, 26370, 9000, 8000, 5370, 4000),
    "scores, third": lambda exe: run_scores(exe, 1, 3, 11, 100, 10001, 500, 0, 123456, 40000),
    "scores, none": lambda exe: run_scores(exe, 2, 2, 20, 5, 2000, 500, 500, 500, 500),
}


def main():
    part = sys.argv[1] if len(sys.argv) > 1 else ""
    ok = True
    with tempfile.TemporaryDirectory() as tmp:
        exe = build(tmp)
        for name, run in SCENES.items():
            if part not in name:
                continue
            wrong, what = run(exe)
            print(f"{'FAIL' if wrong else 'PASS'} {name}: {what}", flush=True)
            for w in wrong[:12]:
                print("   ", w)
            ok &= not wrong
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
