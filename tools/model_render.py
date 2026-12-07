#!/usr/bin/env python3
"""Host 3D model viewer using the exact C port (port/common/{mtx,model}.c).

Compiles the C port for the host, runs it on Saturn model data with real
VDP1 VRAM textures populated via tex_init_tables + tex_load_stage, and
rasterizes the emitted VDP1 commands (Distorted Sprites, Polygons, Scaled
Sprites) in Z-sorted painter's order to PNGs under build/models/.

Stdlib + zlib only (reuses tools/tex2png.py for RGB555/CLUT/PNG helpers).

Usage:
    python3 tools/model_render.py --all-presets
    python3 tools/model_render.py --preset nights -o build/models/nights.png
    python3 tools/model_render.py --preset nightopian -o build/models/nightopian.png
    python3 tools/model_render.py --preset ideya -o build/models/ideya_capture.png
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import tex2png  # noqa: E402
from sh2sys import SaturnSys  # noqa: E402

PRS_DIR = os.path.join(ROOT, "extracted", "usa", "prs")
FILES_DIR = os.path.join(ROOT, "extracted", "usa", "files")
PORT_COMMON = os.path.join(ROOT, "port", "common")
OUT_DIR_DEFAULT = os.path.join(ROOT, "build", "models")

FB_W = 352
FB_H = 224

RUNNER_C = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mtx.h"
#include "model.h"
#include "anim.h"
#include "vdp1_cmd.h"

#define MAX_CMDS 4096

static struct vdp1_cmd g_cmds[MAX_CMDS];
static int32_t g_next[MAX_CMDS];
static uint16_t g_order[MAX_CMDS];
static struct tex_entry g_tex[1024];
static struct dyn_tex_slot g_dyn[64];

static uint8_t *read_all(const char *path, size_t *out_len)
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

int main(int argc, char **argv)
{
    /* argv: tex_table.bin bin_file base_addr scene.bin out_cmds.bin [plmot.bin motion_id frame_idx] */
    if (argc != 6 && argc != 9) return 2;

    size_t tex_len = 0, bin_len = 0;
    uint8_t *tex_raw = read_all(argv[1], &tex_len);
    uint8_t *bin = read_all(argv[2], &bin_len);
    uint32_t base_addr = (uint32_t)strtoul(argv[3], NULL, 0);
    FILE *fsc = fopen(argv[4], "rb");
    FILE *fout = fopen(argv[5], "wb");
    if (!tex_raw || !bin || !fsc || !fout) return 3;

    uint32_t n_tex = (uint32_t)(tex_len / 8);
    if (n_tex > 1024) n_tex = 1024;
    for (uint32_t i = 0; i < n_tex; i++) {
        const uint8_t *p = tex_raw + i * 8;
        g_tex[i].srca = (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
        g_tex[i].size = (uint16_t)(((uint16_t)p[2] << 8) | p[3]);
        g_tex[i].colr = (uint16_t)(((uint16_t)p[4] << 8) | p[5]);
        g_tex[i].pad  = (uint16_t)(((uint16_t)p[6] << 8) | p[7]);
    }
    memset(g_dyn, 0, sizeof(g_dyn));

    struct model_render_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.focal = 0x100;
    ctx.far_clip_obj = 0x03000000;
    ctx.far_clip = 0x03000000;
    ctx.fog_near = 0x7FFF; /* disable distance fog in viewer for clean colours */
    ctx.fog_scale = 0;
    ctx.stage = 0;
    ctx.aspect_mode = 0;
    ctx.model_tex_table = g_tex;
    ctx.model_tex_count = n_tex;
    ctx.dyn_tex_slots = g_dyn;
    ctx.dyn_tex_count = 64;

    struct vdp1_zsort_list zl;
    vdp1_zsort_begin(&zl, g_cmds, g_next, MAX_CMDS, MAX_CMDS - 16, 0, 3);

    if (argc == 9) {
        size_t plmot_len = 0;
        uint8_t *plmot = read_all(argv[6], &plmot_len);
        if (!plmot) return 7;
        int16_t mot_id = (int16_t)atoi(argv[7]);
        uint32_t kf_idx = (uint32_t)atoi(argv[8]);

        struct anim_dir_entry ent;
        anim_read_dir_entry(bin + (0x06029ED4u - base_addr), mot_id, &ent);
        struct anim_pose pose;
        memset(&pose, 0, sizeof(pose));
        if (!anim_decode_keyframe(plmot, (uint32_t)plmot_len, ent.ptr, kf_idx, &pose)) {
            free(plmot);
            return 8;
        }

        const uint8_t *ptbl = bin + (0x06055BCCu - base_addr);
        struct model_raw parts[ANIM_BONE_COUNT];
        for (int i = 0; i < ANIM_BONE_COUNT; i++) {
            uint32_t pa = ((uint32_t)ptbl[i*4]<<24)|((uint32_t)ptbl[i*4+1]<<16)|
                          ((uint32_t)ptbl[i*4+2]<<8)|ptbl[i*4+3];
            const uint8_t *mh = bin + (pa - base_addr);
            uint32_t pts_a = ((uint32_t)mh[0]<<24)|((uint32_t)mh[1]<<16)|((uint32_t)mh[2]<<8)|mh[3];
            parts[i].points = bin + (pts_a - base_addr);
            parts[i].num_points = ((uint32_t)mh[4]<<24)|((uint32_t)mh[5]<<16)|((uint32_t)mh[6]<<8)|mh[7];
            uint32_t pol_a = ((uint32_t)mh[8]<<24)|((uint32_t)mh[9]<<16)|((uint32_t)mh[10]<<8)|mh[11];
            parts[i].polygons = bin + (pol_a - base_addr);
            parts[i].num_polygons = ((uint32_t)mh[12]<<24)|((uint32_t)mh[13]<<16)|((uint32_t)mh[14]<<8)|mh[15];
            uint32_t atr_a = ((uint32_t)mh[16]<<24)|((uint32_t)mh[17]<<16)|((uint32_t)mh[18]<<8)|mh[19];
            parts[i].attrs = bin + (atr_a - base_addr);
            parts[i].normals = NULL;
        }

        struct mtx_stack ms;
        mtx_init(&ms);
        mtx_translate(&ms, 0, 2 << 16, 86 << 16);
        mtx_rot_y(&ms, 0x3000);
        mtx_rot_x(&ms, 0x0400);
        mtx_translate(&ms, pose.trans[0], pose.trans[1], pose.trans[2]);

        struct model_obj_params obj;
        memset(&obj, 0, sizeof(obj));
        obj.scale_4 = 0x0100;
        obj.scale_16 = 0x0100;

        anim_draw_skeleton(&ctx, &ms, &zl, &obj, &pose,
                           bin + (0x06055C08u - base_addr), parts, NULL, NULL);
        free(plmot);
    } else {
    uint32_t n_parts = 0;
    if (fread(&n_parts, 4, 1, fsc) != 1) return 4;

    for (uint32_t i = 0; i < n_parts; i++) {
        /* Per-part record: mod_addr, kind(0=direct,1=bsphere),
         * root_tx, root_ty, root_tz, root_ry, root_rx, root_rz, scale,
         * n_ops, followed by n_ops x {op, a, b, c} (op: 1=translate, 2=rotx, 3=roty, 4=rotz) */
        int32_t hdr[10];
        if (fread(hdr, 4, 10, fsc) != 10) return 5;
        uint32_t mod_addr = (uint32_t)hdr[0];
        uint32_t kind = (uint32_t)hdr[1];
        uint32_t n_ops = (uint32_t)hdr[9];

        struct mtx_stack ms;
        mtx_init(&ms);
        mtx_translate(&ms, hdr[2], hdr[3], hdr[4]);
        mtx_rot_y(&ms, (int16_t)hdr[5]);
        mtx_rot_x(&ms, (int16_t)hdr[6]);
        mtx_rot_z(&ms, (int16_t)hdr[7]);
        mtx_scale(&ms, hdr[8], hdr[8], hdr[8]);

        for (uint32_t op_i = 0; op_i < n_ops; op_i++) {
            int32_t op[4];
            if (fread(op, 4, 4, fsc) != 4) return 6;
            if (op[0] == 1) mtx_translate(&ms, op[1], op[2], op[3]);
            else if (op[0] == 2) mtx_rot_x(&ms, (int16_t)op[1]);
            else if (op[0] == 3) mtx_rot_y(&ms, (int16_t)op[1]);
            else if (op[0] == 4) mtx_rot_z(&ms, (int16_t)op[1]);
        }

        const uint8_t *mh = bin + (mod_addr - base_addr);
        struct model_raw mr;
        uint32_t pts_a = ((uint32_t)mh[0]<<24)|((uint32_t)mh[1]<<16)|((uint32_t)mh[2]<<8)|mh[3];
        mr.points = bin + (pts_a - base_addr);
        mr.num_points = ((uint32_t)mh[4]<<24)|((uint32_t)mh[5]<<16)|((uint32_t)mh[6]<<8)|mh[7];
        uint32_t pol_a = ((uint32_t)mh[8]<<24)|((uint32_t)mh[9]<<16)|((uint32_t)mh[10]<<8)|mh[11];
        mr.polygons = bin + (pol_a - base_addr);
        mr.num_polygons = ((uint32_t)mh[12]<<24)|((uint32_t)mh[13]<<16)|((uint32_t)mh[14]<<8)|mh[15];
        uint32_t atr_a = ((uint32_t)mh[16]<<24)|((uint32_t)mh[17]<<16)|((uint32_t)mh[18]<<8)|mh[19];
        mr.attrs = bin + (atr_a - base_addr);
        mr.normals = NULL;

        struct model_obj_params obj;
        memset(&obj, 0, sizeof(obj));
        obj.scale_4 = 0x0100;
        obj.scale_16 = 0x0100;

        if (kind == 1) {
            poly_draw_model_color(&ctx, &ms, &zl, &obj, &mr, 0);
        } else {
            poly_draw_model(&ctx, &ms, &zl, &obj, &mr, 0, 0);
        }
    }
    }

    uint32_t linked_n = vdp1_zsort_end(&zl, g_order, zl.base_slot + zl.count);
    fwrite(&linked_n, 4, 1, fout);
    for (uint32_t i = 0; i < linked_n; i++) {
        const struct vdp1_cmd *c = &zl.cmds[g_order[i]];
        uint16_t words[16] = {
            c->ctrl, c->link, c->pmod, c->colr,
            c->srca, c->size, (uint16_t)c->xa, (uint16_t)c->ya,
            (uint16_t)c->xb, (uint16_t)c->yb, (uint16_t)c->xc, (uint16_t)c->yc,
            (uint16_t)c->xd, (uint16_t)c->yd, c->grda, c->dummy
        };
        fwrite(words, 2, 16, fout);
    }

    fclose(fsc);
    fclose(fout);
    free(tex_raw);
    free(bin);
    return 0;
}
"""


def load_saturn_vram_and_tex_table(stage=0):
    """Run tex_init_tables (on PLTEX) then tex_load_stage (on PCOM+RD1P) in
    tools/sh2sys to populate real VDP1 VRAM and model_texture_table."""
    emu = SaturnSys()
    emu.load_prog()
    emu.gbr = 0x060FFC00
    emu.wr(0x060FFC00 + 20, 1, stage)
    emu.wr(0x060FFC00 + 142, 2, 0x0010)
    emu.wr(0x060FFC00 + 144, 2, 0x0200)
    emu.wr(0x060FFC00 + 146, 2, 0x4000)

    # 1. Boot textures: PLTEX.BIN at 0x00280000 -> tex_init_tables
    d = open(os.path.join(PRS_DIR, "PLTEX.BIN"), "rb").read()
    buf, off = emu._resolve_ram(0x00280000)
    buf[off:off + len(d)] = d
    emu.run(0x0601EC94)  # tex_init_tables

    # 2. Stage textures: PCOM.BIN at 0x00270000 (overlaps 0x00280000 in LWRAM),
    #    RD1P.BIN at 0x00200010, PRG1P.BIN at 0x060B0000 -> tex_load_stage
    for fn, addr in [
        ("PCOM.BIN", 0x00270000),
        ("RD1P.BIN", 0x00200010),
        ("PRG1P.BIN", 0x060B0000),
    ]:
        p = os.path.join(PRS_DIR, fn)
        if os.path.exists(p):
            d = open(p, "rb").read()
            buf, off = emu._resolve_ram(addr)
            buf[off:off + len(d)] = d
    emu.run(0x0601EBA8)  # tex_load_stage
    end_ptr = emu.rd(0x060FFC00 + 852, 4)
    n_entries = (end_ptr - 0x060ED000) // 8
    tbl_off = 0x060ED000 - 0x06000000
    tex_tbl_bytes = bytes(emu.hwram[tbl_off:tbl_off + n_entries * 8])
    return bytes(emu.vdp1), tex_tbl_bytes


def compile_runner(tmpdir):
    src = os.path.join(tmpdir, "model_runner.c")
    exe = os.path.join(tmpdir, "model_runner")
    with open(src, "w") as f:
        f.write(RUNNER_C)
    subprocess.run([
        "cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror",
        f"-I{PORT_COMMON}",
        src,
        os.path.join(PORT_COMMON, "mtx.c"),
        os.path.join(PORT_COMMON, "model.c"),
        os.path.join(PORT_COMMON, "anim.c"),
        "-o", exe,
    ], check=True)
    return exe


def decode_vdp1_tex(vram, srca, size, pmod, colr, ctrl):
    """Decode a VDP1 texture from VRAM into a (w, h, list[list[(r,g,b,a)]]) grid."""
    w = ((size >> 8) & 0x3F) * 8
    h = size & 0xFF
    if w == 0 or h == 0:
        return 0, 0, []
    tex_off = srca * 8
    cmode = (pmod >> 3) & 7
    spd = (pmod & 0x0040) != 0
    ecd = (pmod & 0x0080) != 0
    hflip = (ctrl & 0x0010) != 0
    vflip = (ctrl & 0x0020) != 0

    pixels = []
    if cmode == 1:
        # 4-bpp CLUT in VDP1 VRAM
        clut_off = colr * 8
        pal = tex2png.decode_clut16(vram, clut_off, transparent_zero=not spd)
        stride = w // 2
        for y in range(h):
            row = []
            base = tex_off + y * stride
            if base + stride > len(vram):
                row = [(0, 0, 0, 0)] * w
            else:
                for x in range(stride):
                    b = vram[base + x]
                    n0, n1 = (b >> 4) & 0xF, b & 0xF
                    p0 = (0, 0, 0, 0) if (not ecd and n0 == 0xF) else pal[n0]
                    p1 = (0, 0, 0, 0) if (not ecd and n1 == 0xF) else pal[n1]
                    row.append(p0)
                    row.append(p1)
            pixels.append(row)
    elif cmode == 5:
        # 16-bpp RGB555 direct
        for y in range(h):
            row = []
            base = tex_off + y * w * 2
            for x in range(w):
                if base + x * 2 + 2 <= len(vram):
                    word = struct.unpack_from(">H", vram, base + x * 2)[0]
                    if not spd and word == 0:
                        row.append((0, 0, 0, 0))
                    else:
                        row.append(tex2png.rgb555_to_rgba(word))
                else:
                    row.append((0, 0, 0, 0))
            pixels.append(row)
    else:
        # Fallback: 4-bpp grayscale
        pal = tex2png.grayscale_pal16(transparent_zero=not spd)
        stride = w // 2
        for y in range(h):
            row = []
            base = tex_off + y * stride
            for x in range(stride):
                b = vram[base + x] if base + x < len(vram) else 0
                row.append(pal[(b >> 4) & 0xF])
                row.append(pal[b & 0xF])
            pixels.append(row)

    if hflip:
        pixels = [list(reversed(r)) for r in pixels]
    if vflip:
        pixels = list(reversed(pixels))
    return w, h, pixels


def raster_tri_tex(fb, p0, p1, p2, uv0, uv1, uv2, tw, th, tpix, half_trans=False):
    x0, y0 = p0
    x1, y1 = p1
    x2, y2 = p2
    minx = max(0, int(min(x0, x1, x2)))
    maxx = min(FB_W - 1, int(max(x0, x1, x2)))
    miny = max(0, int(min(y0, y1, y2)))
    maxy = min(FB_H - 1, int(max(y0, y1, y2)))
    area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0)
    if area == 0:
        return
    inv_area = 1.0 / area
    u0, v0 = uv0
    u1, v1 = uv1
    u2, v2 = uv2

    for y in range(miny, maxy + 1):
        py = y + 0.5
        row_off = y * FB_W * 4
        for x in range(minx, maxx + 1):
            px = x + 0.5
            w0 = ((x1 - px) * (y2 - py) - (y1 - py) * (x2 - px)) * inv_area
            w1 = ((x2 - px) * (y0 - py) - (y2 - py) * (x0 - px)) * inv_area
            w2 = 1.0 - w0 - w1
            if w0 >= -1e-4 and w1 >= -1e-4 and w2 >= -1e-4:
                u = w0 * u0 + w1 * u1 + w2 * u2
                v = w0 * v0 + w1 * v1 + w2 * v2
                tx = max(0, min(tw - 1, int(u * tw)))
                ty = max(0, min(th - 1, int(v * th)))
                r, g, b, a = tpix[ty][tx]
                if a == 0:
                    continue
                idx = row_off + x * 4
                if half_trans:
                    fb[idx + 0] = (fb[idx + 0] + r) >> 1
                    fb[idx + 1] = (fb[idx + 1] + g) >> 1
                    fb[idx + 2] = (fb[idx + 2] + b) >> 1
                    fb[idx + 3] = 255
                else:
                    fb[idx + 0] = r
                    fb[idx + 1] = g
                    fb[idx + 2] = b
                    fb[idx + 3] = 255


def raster_tri_solid(fb, p0, p1, p2, rgba, half_trans=False):
    x0, y0 = p0
    x1, y1 = p1
    x2, y2 = p2
    minx = max(0, int(min(x0, x1, x2)))
    maxx = min(FB_W - 1, int(max(x0, x1, x2)))
    miny = max(0, int(min(y0, y1, y2)))
    maxy = min(FB_H - 1, int(max(y0, y1, y2)))
    area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0)
    if area == 0:
        return
    inv_area = 1.0 / area
    r, g, b, _ = rgba
    for y in range(miny, maxy + 1):
        py = y + 0.5
        row_off = y * FB_W * 4
        for x in range(minx, maxx + 1):
            px = x + 0.5
            w0 = ((x1 - px) * (y2 - py) - (y1 - py) * (x2 - px)) * inv_area
            w1 = ((x2 - px) * (y0 - py) - (y2 - py) * (x0 - px)) * inv_area
            w2 = 1.0 - w0 - w1
            if w0 >= -1e-4 and w1 >= -1e-4 and w2 >= -1e-4:
                idx = row_off + x * 4
                if half_trans:
                    fb[idx + 0] = (fb[idx + 0] + r) >> 1
                    fb[idx + 1] = (fb[idx + 1] + g) >> 1
                    fb[idx + 2] = (fb[idx + 2] + b) >> 1
                    fb[idx + 3] = 255
                else:
                    fb[idx + 0] = r
                    fb[idx + 1] = g
                    fb[idx + 2] = b
                    fb[idx + 3] = 255


def rasterize_cmds(vram, cmds, bg=(22, 26, 48, 255)):
    fb = bytearray(FB_W * FB_H * 4)
    for i in range(0, len(fb), 4):
        fb[i:i + 4] = bytes(bg)

    tex_cache = {}
    for words in cmds:
        ctrl, _link, pmod, colr, srca, size = words[0:6]
        xa, ya, xb, yb, xc, yc, xd, yd = [struct.unpack("<h", struct.pack("<H", w))[0] for w in words[6:14]]
        ctype = ctrl & 0xF
        half_trans = (pmod & 0x0007) == 3

        if ctype == 2:
            key = (srca, size, pmod, colr, ctrl & 0x30)
            if key not in tex_cache:
                tex_cache[key] = decode_vdp1_tex(vram, srca, size, pmod, colr, ctrl)
            tw, th, tpix = tex_cache[key]
            if tw > 0 and th > 0:
                raster_tri_tex(fb, (xa, ya), (xb, yb), (xc, yc),
                               (0.0, 0.0), (1.0, 0.0), (1.0, 1.0), tw, th, tpix, half_trans)
                raster_tri_tex(fb, (xa, ya), (xc, yc), (xd, yd),
                               (0.0, 0.0), (1.0, 1.0), (0.0, 1.0), tw, th, tpix, half_trans)
        elif ctype == 4:
            rgba = tex2png.rgb555_to_rgba(colr)
            raster_tri_solid(fb, (xa, ya), (xb, yb), (xc, yc), rgba, half_trans)
            raster_tri_solid(fb, (xa, ya), (xc, yc), (xd, yd), rgba, half_trans)
        elif ctype == 1:
            # Embedded scaled sprite: centered at (xa, ya) with width xb, height yb
            key = (srca, size, pmod, colr, ctrl & 0x30)
            if key not in tex_cache:
                tex_cache[key] = decode_vdp1_tex(vram, srca, size, pmod, colr, ctrl)
            tw, th, tpix = tex_cache[key]
            if tw > 0 and th > 0 and xb > 0 and yb > 0:
                x0, y0 = xa - xb // 2, ya - yb // 2
                x1, y1 = x0 + xb, y0 + yb
                raster_tri_tex(fb, (x0, y0), (x1, y0), (x1, y1),
                               (0.0, 0.0), (1.0, 0.0), (1.0, 1.0), tw, th, tpix, half_trans)
                raster_tri_tex(fb, (x0, y0), (x1, y1), (x0, y1),
                               (0.0, 0.0), (1.0, 1.0), (0.0, 1.0), tw, th, tpix, half_trans)

    rows = [fb[y * FB_W * 4:(y + 1) * FB_W * 4] for y in range(FB_H)]
    return rows


def build_nights_scene():
    """Assemble all 15 parts of NiGHTS (0x06055BCC) using bone offsets at 0x06055C08."""
    nights = open(os.path.join(FILES_DIR, "0NIGHTS"), "rb").read()
    base = 0x06004000
    part_addrs = struct.unpack_from(">15I", nights, 0x06055BCC - base)
    bones = [struct.unpack_from(">3i", nights, 0x06055C08 - base + i * 12) for i in range(15)]

    # Root camera placement: facing slightly 3/4 toward camera
    root_tx, root_ty, root_tz = 0, 2 << 16, 86 << 16
    root_ry, root_rx, root_rz = 0x3000, 0x0400, 0
    scale = 0x10000

    # Bone parent chains + hero pose rotations (arms angled down/out, legs straight down)
    # Op: (1, tx, ty, tz)=translate, (2, ang, 0, 0)=rot_x, (3, ang, 0, 0)=rot_y, (4, ang, 0, 0)=rot_z
    def t(i):
        return (1, bones[i][0], bones[i][1], bones[i][2])

    chains = [
        [t(0)],                                                             # 0: pelvis
        [t(0), t(1)],                                                       # 1: torso
        [t(0), t(1), t(2)],                                                 # 2: head
        [t(0), t(1), t(3), (4, 0x2600, 0, 0)],                              # 3: L upper arm
        [t(0), t(1), t(3), (4, 0x2600, 0, 0), t(4), (4, 0x0C00, 0, 0)],     # 4: L forearm
        [t(0), t(1), t(3), (4, 0x2600, 0, 0), t(4), (4, 0x0C00, 0, 0), t(5)],  # 5: L hand
        [t(0), t(1), t(6), (4, 0x2600, 0, 0)],                              # 6: R upper arm
        [t(0), t(1), t(6), (4, 0x2600, 0, 0), t(7), (4, 0x0C00, 0, 0)],     # 7: R forearm
        [t(0), t(1), t(6), (4, 0x2600, 0, 0), t(7), (4, 0x0C00, 0, 0), t(8)],  # 8: R hand
        [t(0), t(9), (4, 0x3D00, 0, 0)],                                    # 9: L thigh
        [t(0), t(9), (4, 0x3D00, 0, 0), t(10), (4, 0x0600, 0, 0)],          # 10: L shin
        [t(0), t(9), (4, 0x3D00, 0, 0), t(10), (4, 0x0600, 0, 0), t(11)],   # 11: L foot
        [t(0), t(12), (4, 0x4300, 0, 0)],                                   # 12: R thigh
        [t(0), t(12), (4, 0x4300, 0, 0), t(13), (4, 0x0600, 0, 0)],         # 13: R shin
        [t(0), t(12), (4, 0x4300, 0, 0), t(13), (4, 0x0600, 0, 0), t(14)],  # 14: R foot
    ]
    parts = []
    for i in range(15):
        parts.append((part_addrs[i], 0, root_tx, root_ty, root_tz, root_ry, root_rx, root_rz, scale, chains[i]))
    return os.path.join(FILES_DIR, "0NIGHTS"), 0x06004000, parts


def build_nightopian_scene():
    # Nightopian Egg in PCOMH.BIN (0x0608B194, 12-byte bounding radius header -> kind=1)
    parts = [
        (0x0608B194, 1, 0, 0, 96 << 16, 0x6800, 0x0800, 0, 0x10000, []),
    ]
    return os.path.join(PRS_DIR, "PCOMH.BIN"), 0x06080000, parts


def build_ideya_scene():
    # Ideya Capture in PCOMH.BIN (0x0608C718, 12-byte bounding radius header -> kind=1)
    parts = [
        (0x0608C718, 1, 0, 0, 110 << 16, 0x1800, 0x0A00, 0, 0x10000, []),
    ]
    return os.path.join(PRS_DIR, "PCOMH.BIN"), 0x06080000, parts


def render_scene(exe, tmpdir, vram, tex_tbl_bytes, bin_path, base_addr, parts, out_png):
    tex_p = os.path.join(tmpdir, "tex_tbl.bin")
    sc_p = os.path.join(tmpdir, "scene.bin")
    out_p = os.path.join(tmpdir, "cmds.bin")
    with open(tex_p, "wb") as f:
        f.write(tex_tbl_bytes)
    with open(sc_p, "wb") as f:
        f.write(struct.pack("<I", len(parts)))
        for mod_addr, kind, tx, ty, tz, ry, rx, rz, sc, ops in parts:
            f.write(struct.pack("<2I7iI", mod_addr, kind, tx, ty, tz, ry, rx, rz, sc, len(ops)))
            for op in ops:
                f.write(struct.pack("<4i", *op))

    subprocess.run([exe, tex_p, bin_path, hex(base_addr), sc_p, out_p], check=True)
    with open(out_p, "rb") as f:
        n_cmds = struct.unpack("<I", f.read(4))[0]
        cmds = [struct.unpack("<16H", f.read(32)) for _ in range(n_cmds)]

    os.makedirs(os.path.dirname(os.path.abspath(out_png)), exist_ok=True)
    rows = rasterize_cmds(vram, cmds)
    tex2png.write_png(out_png, FB_W, FB_H, rows)
    return n_cmds


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--preset", choices=["nights", "nightopian", "ideya"],
                    help="Built-in model preset to render")
    ap.add_argument("--all-presets", action="store_true",
                    help="Render nights, nightopian, and ideya_capture into build/models/")
    ap.add_argument("--bin", help="Custom binary file path")
    ap.add_argument("--base", type=lambda s: int(s, 0), help="Load address of custom binary")
    ap.add_argument("--addr", type=lambda s: int(s, 0), help="Model header address")
    ap.add_argument("--bsphere", action="store_true", help="Model has 12-byte bounding-radius header")
    ap.add_argument("--z", type=int, default=120, help="Camera Z distance for custom model")
    ap.add_argument("--ry", type=int, default=0x2000, help="Y rotation (16-bit angle)")
    ap.add_argument("--motion", type=int, default=None,
                    help="Render NiGHTS in PLMOT motion ID (0..229)")
    ap.add_argument("--frame", type=int, default=0,
                    help="30Hz keyframe index within --motion (default: 0)")
    ap.add_argument("-o", "--out", help="Output PNG path")
    args = ap.parse_args()

    vram, tex_tbl = load_saturn_vram_and_tex_table(stage=0)

    with tempfile.TemporaryDirectory() as tmpdir:
        exe = compile_runner(tmpdir)
        if args.motion is not None:
            tex_p = os.path.join(tmpdir, "tex_tbl.bin")
            sc_p = os.path.join(tmpdir, "scene.bin")
            out_p = os.path.join(tmpdir, "cmds.bin")
            with open(tex_p, "wb") as f:
                f.write(tex_tbl)
            with open(sc_p, "wb") as f:
                f.write(struct.pack("<I", 0))
            subprocess.run([
                exe, tex_p, os.path.join(FILES_DIR, "0NIGHTS"), hex(0x06004000),
                sc_p, out_p, os.path.join(PRS_DIR, "PLMOT.BIN"),
                str(args.motion), str(args.frame),
            ], check=True)
            with open(out_p, "rb") as f:
                n_cmds = struct.unpack("<I", f.read(4))[0]
                cmds = [struct.unpack("<16H", f.read(32)) for _ in range(n_cmds)]
            out_png = args.out or os.path.join(OUT_DIR_DEFAULT, f"nights_m{args.motion:03d}_f{args.frame:02d}.png")
            os.makedirs(os.path.dirname(os.path.abspath(out_png)), exist_ok=True)
            rows = rasterize_cmds(vram, cmds)
            tex2png.write_png(out_png, FB_W, FB_H, rows)
            print(f"NiGHTS motion={args.motion} frame={args.frame} -> {out_png} ({n_cmds} VDP1 cmds)")
        elif args.all_presets or (not args.preset and not args.bin):
            for name, fn, out_name in [
                ("NiGHTS", build_nights_scene, "nights.png"),
                ("Nightopian", build_nightopian_scene, "nightopian.png"),
                ("Ideya Capture", build_ideya_scene, "ideya_capture.png"),
            ]:
                bp, ba, parts = fn()
                out_p = os.path.join(OUT_DIR_DEFAULT, out_name)
                nc = render_scene(exe, tmpdir, vram, tex_tbl, bp, ba, parts, out_p)
                print(f"{name:14s} -> {out_p} ({nc} VDP1 cmds)")
        elif args.preset:
            fn = {"nights": build_nights_scene, "nightopian": build_nightopian_scene, "ideya": build_ideya_scene}[args.preset]
            bp, ba, parts = fn()
            out_p = args.out or os.path.join(OUT_DIR_DEFAULT, f"{args.preset}.png")
            nc = render_scene(exe, tmpdir, vram, tex_tbl, bp, ba, parts, out_p)
            print(f"{args.preset} -> {out_p} ({nc} VDP1 cmds)")
        else:
            parts = [(args.addr, 1 if args.bsphere else 0, 0, 0, args.z << 16, args.ry, 0x0600, 0, 0x10000, [])]
            out_p = args.out or os.path.join(OUT_DIR_DEFAULT, f"model_{args.addr:08X}.png")
            nc = render_scene(exe, tmpdir, vram, tex_tbl, args.bin, args.base, parts, out_p)
            print(f"0x{args.addr:08X} -> {out_p} ({nc} VDP1 cmds)")


if __name__ == "__main__":
    main()
