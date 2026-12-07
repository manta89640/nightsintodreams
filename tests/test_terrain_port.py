#!/usr/bin/env python3
"""Differential test: port/common/terrain.c vs. original SH-2 (func_0600F212/F2F0).

Runs all 7 terrain stages across random and targeted cameras in both the Saturn
SH-2 system harness (tools/sh2sys) and the compiled C port, comparing every
emitted VDP1 command, Gouraud table, Z-sort bucket, and final linked order.
"""
import argparse
from concurrent.futures import ProcessPoolExecutor
import os
import random
import struct
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
from sh2sys import SaturnSys  # noqa: E402

PRS_DIR = os.path.join(ROOT, "extracted", "usa", "prs")
PORT_COMMON = os.path.join(ROOT, "port", "common")

LIST0_BASE = 0x060DC000
LIST1_BASE = 0x060E2000
VDP1_LEFT1_INIT = 758
FAR_CLIP = 0x03000000
FOCAL = 0x0100

STAGES = [
    (0, "ALPS"),
    (2, "SNOW"),
    (4, "FORES"),
    (6, "OCEAN"),
    (7, "REALA"),
    (8, "RUBBE"),
    (10, "MAGNE"),
]

HARNESS_C = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "be.h"
#include "landscape.h"
#include "terrain.h"

static uint8_t *read_file(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    uint8_t *b = malloc((size_t)n);
    if (!b) { fclose(f); return NULL; }
    if (n > 0 && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); fclose(f); return NULL; }
    fclose(f);
    *out_len = (size_t)n;
    return b;
}

/* Minimal land_patch for host harness without asset.c/platform.h */
const uint8_t *land_patch(const struct land *l, unsigned g, unsigned row, unsigned col)
{
    const struct land_grid *grid = &l->grid[g];
    if (g > 1 || row >= grid->rows || col >= grid->cols) return NULL;
    uint32_t p = be32(grid->cells + (row * grid->cols + col) * 4);
    if (p == 0 || (p & 0x80000000u)) return NULL;
    p -= 0x00200000u;
    if (p + 0x24Cu > l->grd_size) return NULL;
    return l->grd + p;
}

static bool load_raw_grd(struct land *t, const char *grd_path)
{
    memset(t, 0, sizeof *t);
    t->grd = read_file(grd_path, &t->grd_size);
    if (!t->grd || t->grd_size < 16) return false;
    for (unsigned g = 0; g < 2; g++) {
        uint32_t p = be32(t->grd + g * 4);
        if (p == 0xFFFFFFFFu) continue;
        p -= 0x00200000u;
        unsigned cols = be16(t->grd + p), rows = be16(t->grd + p + 2);
        t->grid[g] = (struct land_grid){ cols, rows, t->grd + p + 4 };
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc != 4) return 2;
    uint8_t stage = (uint8_t)atoi(argv[1]);
    struct land land;
    if (!load_raw_grd(&land, argv[2])) return 3;

    FILE *fin = fopen(argv[3], "rb");
    if (!fin) return 4;

    uint32_t n_cases = 0;
    if (fread(&n_cases, 4, 1, fin) != 1) return 5;

    struct terrain_state st;
    terrain_init(&st, stage, 0x060DC000u, 0x060E2000u, 758);

    static struct terrain_out out;
    for (uint32_t i = 0; i < n_cases; i++) {
        int32_t buf[16];
        if (fread(buf, 4, 16, fin) != 16) return 6;
        struct terrain_cam cam;
        memset(&cam, 0, sizeof cam);
        cam.x = buf[0]; cam.y = buf[1]; cam.z = buf[2];
        cam.sin_yaw = buf[3]; cam.cos_yaw = buf[4];
        cam.sin_pitch = buf[5]; cam.cos_pitch = buf[6];
        cam.focal = (int16_t)buf[7];
        cam.far_clip = buf[8];
        cam.player_x = buf[9]; cam.player_y = buf[10]; cam.player_z = buf[11];
        cam.rubber_x = (int16_t)buf[12];
        cam.rubber_amp = (int16_t)buf[13];
        cam.rubber_z = (int16_t)buf[14];
        cam.rubber_grid = (uint16_t)buf[15];

        terrain_render(&st, &land, &cam, &out);

        uint32_t hdr[3] = { out.count, out.vdp1_left1_end, out.gouraud_bytes };
        fwrite(hdr, 4, 3, stdout);
        for (unsigned k = 0; k < out.count; k++) {
            const struct terrain_cmd *c = &out.cmds[k];
            uint16_t rec[20] = {
                c->ctrl, c->link, c->pmod, c->colr, c->srca, c->size,
                (uint16_t)c->xa, (uint16_t)c->ya, (uint16_t)c->xb, (uint16_t)c->yb,
                (uint16_t)c->xc, (uint16_t)c->yc, (uint16_t)c->xd, (uint16_t)c->yd,
                c->grda, c->gouraud[0], c->gouraud[1], c->gouraud[2], c->gouraud[3],
                c->z_bucket
            };
            fwrite(rec, 2, 20, stdout);
        }
        fwrite(out.linked_order, 2, out.count, stdout);
    }
    fclose(fin);
    free(land.grd);
    return 0;
}
"""


def load_sin_table(bin0):
    # sin_table at 0x06007E04, cos_table at 0x06008604 (quarter turn = 1024 -> 4096/turn, 2.14)
    off = 0x06007E04 - 0x06004000
    return struct.unpack_from(">5120h", bin0, off)


def sincos_2_14(sin_tbl, angle_12bit):
    a = angle_12bit & 4095
    s = sin_tbl[a]
    c = sin_tbl[a + 1024]
    return (s & 0xFFFF) << 16, (c & 0xFFFF) << 16


def run_sh2_case(emu, cam_tuple):
    (cx, cy, cz, sy, cyw, sp, cp, focal, far_clip, px, py, pz, rx, ramp, rz, rgrid) = cam_tuple
    # Clear list-1 z-sort buckets (0x060E9000, 512 * 8 = 0x1000 bytes)
    emu.hwram[0xE9000:0xEA000] = bytes(0x1000)
    # Set VDP1 pointers & counters
    emu.wr(0x060FFC00 + 0x328, 4, LIST0_BASE)
    emu.wr(0x060FFC00 + 0x32C, 4, LIST1_BASE)
    emu.wr(0x060FFF28, 4, LIST0_BASE)  # base for z-sort link offset
    emu.wr(0x060FFC00 + 0x060, 4, LIST1_BASE)  # vdp1_wp1
    emu.wr(0x060FFC00 + 0x04A, 2, VDP1_LEFT1_INIT)  # GBR_VDP1_LEFT1
    emu.wr(0x060FFC00 + 0x310, 4, far_clip)  # GBR_FAR_CLIP_OBJ
    # Rubber bounce impulse inputs (D_060DB326..D_060DB32B, D_060DB55C)
    emu.wr(0x060DB326, 2, rx & 0xFFFF)
    emu.wr(0x060DB328, 2, ramp & 0xFFFF)
    emu.wr(0x060DB32A, 2, rz & 0xFFFF)
    emu.wr(0x060DB55C, 2, rgrid & 0xFFFF)
    # Player object at 0x060F4000
    pobj = 0x060F4000
    emu.wr(0x060F3064, 4, pobj)
    emu.wr(pobj + 48, 4, px & 0xFFFFFFFF)
    emu.wr(pobj + 52, 4, py & 0xFFFFFFFF)
    emu.wr(pobj + 56, 4, pz & 0xFFFFFFFF)
    # Camera at 0x060FFCA0
    cam = 0x060FFCA0
    emu.wr(cam + 0, 4, cx & 0xFFFFFFFF)
    emu.wr(cam + 4, 4, cy & 0xFFFFFFFF)
    emu.wr(cam + 8, 4, cz & 0xFFFFFFFF)
    emu.wr(cam + 12, 4, sy & 0xFFFFFFFF)
    emu.wr(cam + 16, 4, cyw & 0xFFFFFFFF)
    emu.wr(cam + 20, 4, sp & 0xFFFFFFFF)
    emu.wr(cam + 24, 4, cp & 0xFFFFFFFF)
    emu.wr(cam + 28, 2, focal & 0xFFFF)
    emu.wr(cam + 30, 2, focal & 0xFFFF)

    emu.r[15] = 0x060FF800
    emu.r[0] = emu.r[15]
    emu.gbr = 0x060FFC00
    emu.run(0x0600F212)

    wp_end = emu.rd(0x060FFC00 + 0x060, 4)
    count = (wp_end - LIST1_BASE) // 32
    left1_end = emu.rd(0x060FFC00 + 0x04A, 2)
    grda_bytes = emu.rd(0x060DAD18, 4)

    # Run list-1 z-sort linking (exact mirror of vdp1_cmdlist_end for list 1)
    linked_order = []
    prev_tail = None
    bucket_of = [0] * count
    for b in range(511, -1, -1):
        head = emu.rd(0x060E9000 + b * 8, 4)
        if head == 0:
            continue
        tail = emu.rd(0x060E9000 + b * 8 + 4, 4)
        if prev_tail is not None:
            emu.wr(prev_tail + 2, 2, (head - LIST0_BASE) >> 3)
        cur = head
        while True:
            idx = (cur - LIST1_BASE) // 32
            linked_order.append(idx)
            bucket_of[idx] = b
            if cur == tail:
                break
            lnk = emu.rd(cur + 2, 2)
            cur = LIST0_BASE + (lnk << 3)
        prev_tail = tail
    if prev_tail is not None:
        emu.wr(prev_tail + 2, 2, (wp_end - LIST0_BASE) >> 3)

    cmds = []
    for i in range(count):
        a = LIST1_BASE + i * 32
        w = struct.unpack_from(">15H", emu.hwram, a - 0x06000000)
        g = struct.unpack_from(">4H", emu.hwram, (0x060D9518 - 0x06000000) + i * 8)
        # ctrl, link, pmod, colr, srca, size, xa..yd, grda, g0..g3, z_bucket
        cmds.append((w[0], w[1], w[2], w[3], w[4], w[5],
                     w[6], w[7], w[8], w[9], w[10], w[11], w[12], w[13],
                     w[14], g[0], g[1], g[2], g[3], bucket_of[i]))
    return count, left1_end, grda_bytes, cmds, linked_order


def make_cameras(stage, stem, sin_tbl, n_random, rng):
    grd = open(os.path.join(PRS_DIR, "GRD%s.BIN" % stem), "rb").read()
    h0 = struct.unpack_from(">I", grd, 0)[0] - 0x00200000
    cols, rows = struct.unpack_from(">2H", grd, h0)
    patch_u = 512 if stage == 7 else 256
    map_w = cols * patch_u
    map_h = rows * patch_u

    # Estimate typical ground height in world units (stored_y / 4)
    ys = []
    for i in range(cols * rows):
        ptr = struct.unpack_from(">I", grd, h0 + 4 + i * 4)[0]
        if 0 < ptr < 0x80000000:
            po = ptr - 0x00200000
            lo, hi = struct.unpack_from(">2h", grd, po + 4)
            ys.append((lo + hi) // 8)
    avg_y = sum(ys) // len(ys) if ys else 1000

    cases = []
    # Targeted cases:
    # 1. Center looking across the map
    sy, cyw = sincos_2_14(sin_tbl, 0)
    sp, cp = sincos_2_14(sin_tbl, 160)
    cases.append(((map_w // 2) << 16, (avg_y + 160) << 16, (map_h // 4) << 16,
                  sy, cyw, sp, cp, FOCAL, FAR_CLIP, 0x0E000000, 0x0C000000, 0, 0, 0, 0, 0))
    # 1b. Wide/high downward view to hit the 757-quad cap on dense stages
    sp_dn, cp_dn = sincos_2_14(sin_tbl, -320)
    cases.append(((map_w // 2) << 16, (avg_y + 420) << 16, (map_h // 3) << 16,
                  sy, cyw, sp_dn, cp_dn, FOCAL, 0x05000000, 0x0E000000, 0x0C000000, 0, 0, 0, 0, 0))
    # 2. Exact patch boundary (x % patch_u == 0, z % patch_u == 0)
    cases.append(((cols // 2 * patch_u) << 16, (avg_y + 120) << 16, (rows // 2 * patch_u) << 16,
                  sy, cyw, sp, cp, FOCAL, FAR_CLIP, 0x0E000000, 0x0C000000, 0, 0, 0, 0, 0))
    # 3. Map corners and edges
    for (ex, ez, yaw) in [
        (0, 0, 512), (map_w, 0, 1536), (0, map_h, 3584), (map_w, map_h, 2560),
        (-256, map_h // 2, 1024), (map_w + 256, map_h // 2, 3072),
    ]:
        sy, cyw = sincos_2_14(sin_tbl, yaw)
        sp, cp = sincos_2_14(sin_tbl, 96)
        cases.append((ex << 16, (avg_y + 200) << 16, ez << 16,
                      sy, cyw, sp, cp, FOCAL, FAR_CLIP, 0x0E000000, 0x0C000000, 0, 0, 0, 0, 0))
    # 4. Stage-specific hook triggers
    if stage == 2:
        sy, cyw = sincos_2_14(sin_tbl, 400)
        sp, cp = sincos_2_14(sin_tbl, 120)
        cases.append(((map_w // 2) << 16, (avg_y + 120) << 16, (map_h // 2) << 16,
                      sy, cyw, sp, cp, FOCAL, FAR_CLIP, 0, 0x08000000, 0, 0, 0, 0, 0))
        cases.append(((map_w // 2) << 16, (avg_y + 120) << 16, (map_h // 2) << 16,
                      sy, cyw, sp, cp, FOCAL, FAR_CLIP, 0, 0x0B800000, 0, 0, 0, 0, 0))
    elif stage == 4:
        sy, cyw = sincos_2_14(sin_tbl, 0)
        sp, cp = sincos_2_14(sin_tbl, 120)
        cases.append(((map_w // 2) << 16, (avg_y + 150) << 16, (map_h // 2) << 16,
                      sy, cyw, sp, cp, FOCAL, FAR_CLIP, 0x0A000000, 0, 0x06000000, 0, 0, 0, 0))
    elif stage == 8:
        # Multi-frame Rubber bounce impulse sequence over dense ground patches
        sy, cyw = sincos_2_14(sin_tbl, 0)
        sp, cp = sincos_2_14(sin_tbl, -200)
        bx0, bz0 = map_w // 2, map_h // 2
        for (rx, ramp, rz) in [
            (bx0, 160, bz0),
            (bx0 + 17, 240, bz0 + 13),
            (bx0 + 17, -180, bz0 + 13),
            (bx0 + 64, 120, bz0 + 48),
            (bx0 + 64, 0, bz0 + 48),
        ]:
            cases.append((bx0 << 16, (avg_y + 240) << 16, (bz0 - 300) << 16,
                          sy, cyw, sp, cp, FOCAL, FAR_CLIP, 0x0E000000, 0x0C000000, 0,
                          rx, ramp, rz, 0))

    # Random cameras across and around the map
    for _ in range(n_random):
        cx = rng.randint(-512, map_w + 512) << 16
        cz = rng.randint(-512, map_h + 512) << 16
        cy = (avg_y + rng.randint(-200, 600)) << 16
        yaw = rng.randint(0, 4095)
        pitch = rng.randint(-512, 512) & 4095
        sy, cyw = sincos_2_14(sin_tbl, yaw)
        sp, cp = sincos_2_14(sin_tbl, pitch)
        py = rng.choice([0x08000000, 0x0C000000]) if stage == 2 else 0x0C000000
        cases.append((cx, cy, cz, sy, cyw, sp, cp, FOCAL, FAR_CLIP, 0x0E000000, py, 0, 0, 0, 0, 0))
    return cases


def run_stage_worker(worker_args):
    stage, stem, n_random, seed, hbin, tmp = worker_args
    bin0 = open(os.path.join(ROOT, "extracted", "usa", "files", "0NIGHTS"), "rb").read()
    sin_tbl = load_sin_table(bin0)
    rng = random.Random(seed + stage * 1009)
    cases = make_cameras(stage, stem, sin_tbl, n_random, rng)

    in_path = os.path.join(tmp, "in_%s.bin" % stem)
    with open(in_path, "wb") as f:
        f.write(struct.pack("<I", len(cases)))
        for c in cases:
            f.write(struct.pack("<16i", *[
                x - (1 << 32) if x >= (1 << 31) else x for x in c
            ]))
    grd_path = os.path.join(PRS_DIR, "GRD%s.BIN" % stem)
    c_raw = subprocess.run([hbin, str(stage), grd_path, in_path],
                           check=True, capture_output=True).stdout

    emu = SaturnSys()
    emu.load_prog()
    emu.load_stage(stem)
    emu.wr(0x060FFC00 + 20, 1, stage)
    emu.wr(0x060FFC00 + 60, 1, 0)
    emu.run(0x0600EE48)

    pos = 0
    passed = 0
    max_q = 0
    for ci, cam_t in enumerate(cases):
        c_cnt, c_left, c_gbytes = struct.unpack_from("<3I", c_raw, pos)
        pos += 12
        c_cmds = []
        for _ in range(c_cnt):
            c_cmds.append(struct.unpack_from("<20H", c_raw, pos))
            pos += 40
        c_order = list(struct.unpack_from("<%dH" % c_cnt, c_raw, pos))
        pos += c_cnt * 2

        s_cnt, s_left, s_gbytes, s_cmds, s_order = run_sh2_case(emu, cam_t)
        if s_cnt > max_q:
            max_q = s_cnt

        if (c_cnt, c_left, c_gbytes) != (s_cnt, s_left, s_gbytes):
            return (stage, stem, passed, len(cases), max_q,
                    "FAIL %s case %d: hdr C=(%d,%d,%d) SH2=(%d,%d,%d)" % (
                        stem, ci, c_cnt, c_left, c_gbytes, s_cnt, s_left, s_gbytes))
        if c_cmds != s_cmds:
            for k in range(c_cnt):
                if c_cmds[k] != s_cmds[k]:
                    return (stage, stem, passed, len(cases), max_q,
                            "FAIL %s case %d cmd %d:\n  C  =%s\n  SH2=%s" % (
                                stem, ci, k, [hex(x) for x in c_cmds[k]], [hex(x) for x in s_cmds[k]]))
        if c_order != s_order:
            return (stage, stem, passed, len(cases), max_q,
                    "FAIL %s case %d linked_order mismatch" % (stem, ci))
        passed += 1

    return (stage, stem, passed, len(cases), max_q, None)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-n", "--num", type=int, default=200, help="Random cameras per stage (default: 200)")
    ap.add_argument("--seed", type=int, default=19960619)
    ap.add_argument("--stages", nargs="*", help="Filter stage stems (e.g. ALPS SNOW)")
    args = ap.parse_args()

    t0 = time.time()
    selected = [(s, st) for (s, st) in STAGES if not args.stages or st in args.stages]

    with tempfile.TemporaryDirectory() as tmp:
        hc = os.path.join(tmp, "harness.c")
        hbin = os.path.join(tmp, "harness")
        open(hc, "w").write(HARNESS_C)
        subprocess.run(
            ["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror", "-pedantic",
             "-I", PORT_COMMON, hc, os.path.join(PORT_COMMON, "terrain.c"), "-o", hbin],
            check=True,
        )

        work = [(s, st, args.num, args.seed, hbin, tmp) for (s, st) in selected]
        with ProcessPoolExecutor(max_workers=len(work)) as pool:
            results = list(pool.map(run_stage_worker, work))

        total_pass = total_cases = 0
        any_cap = False
        for stage, stem, passed, total, max_q, err in results:
            if err:
                print(err, file=sys.stderr)
                return 1
            total_pass += passed
            total_cases += total
            if max_q == 757:
                any_cap = True
            print("  %-6s (stage %2d): %d/%d exact (max_quads=%d)" % (stem, stage, passed, total, max_q))

    print("test_terrain_port: OK (%d/%d cases across %d stages, hit_757_cap=%s, %.1fs)" % (
        total_pass, total_cases, len(selected), any_cap, time.time() - t0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
