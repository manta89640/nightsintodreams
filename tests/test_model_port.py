#!/usr/bin/env python3
"""Differential test: port/common/{mtx,model,sprite}.c vs. original SH-2.

Verifies:
  1. Matrix stack (mtx_init/push/pop/rot_x/rot_y/rot_z/translate/scale/
     transform_points) and lighting (light_set_dir, light_shade_model)
  2. 3D model renderer (poly_draw_model, poly_draw_model_color, fog, Z-sort,
     clipping, embedded billboards, dynamic textures, budget cap) across every
     model in 0NIGHTS, PCOMH, MCOMH, RD1PH..RD7PH, and RD1MH..RD7MH
  3. All 5 sprite paths (spr_draw_obj, spr_draw_billboard,
     spr_draw_billboard_unscaled, spr_draw_2d, spr_draw_list)

Every emitted VDP1 command (all 16 words), Gouraud table, Z-sort bucket,
and final linked order is compared bit-for-bit against tools/sh2sys.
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
FILES_DIR = os.path.join(ROOT, "extracted", "usa", "files")
PORT_COMMON = os.path.join(ROOT, "port", "common")

# Saturn addresses from 0NIGHTS
ADDR_MTX_INIT = 0x0600C9C8
ADDR_MTX_PUSH_ID = 0x0600C9F2
ADDR_MTX_PUSH = 0x0600CA24
ADDR_MTX_POP = 0x0600CA4E
ADDR_MTX_ROT_X = 0x0600CA7A
ADDR_MTX_ROT_Y = 0x0600CAF8
ADDR_MTX_ROT_Z = 0x0600CB68
ADDR_MTX_TRANSLATE = 0x0600CBDA
ADDR_MTX_XFORM_PTS = 0x0600CC34
ADDR_LIGHT_SET_DIR = 0x0600CC8E
ADDR_LIGHT_STRUCT = 0x0600CD50
ADDR_LIGHT_SHADE = 0x0600CF6C
ADDR_MTX_SCALE = 0x0600D018

ADDR_ASPECT_PATCH = 0x0601EA2C
ADDR_ASPECT_TABLE = 0x0601EA68
ADDR_ASPECT_MODE = 0x060CB001

ADDR_VDP1_BEGIN = 0x0601F068
ADDR_VDP1_END = 0x0601F168
ADDR_POLY_DRAW = 0x0601F434
ADDR_POLY_DRAW_BIAS = 0x0601F428
ADDR_POLY_DRAW_REV = 0x0601F42C
ADDR_POLY_DRAW_COLOR = 0x0601F4A0

ADDR_SPR_DRAW_OBJ = 0x060204EE
ADDR_SPR_DRAW_BB_UNSCALED = 0x060208FA
ADDR_SPR_DRAW_BB = 0x06020906
ADDR_SPR_DRAW_LIST = 0x06047B44
ADDR_SPR_DRAW_2D = 0x06047BCC
ADDR_SPR_2D_BASE = 0x06047DDC
ADDR_SPR_2D_Z = 0x06047B40

ADDR_MODEL_TEX_TBL = 0x060ED000
ADDR_SPR_TEX_TBL = 0x060EE800
ADDR_DYN_TEX_SLOTS = 0x060FC000  # overwritten below from symbol lookup
ADDR_ZSORT_BUCKETS0 = 0x060E8000
ADDR_ZSORT_BUCKETS1 = 0x060E9000
ADDR_LIST0_BASE = 0x060DC000
ADDR_LIST1_BASE = 0x060E2000
ADDR_GBR = 0x060FFC00
ADDR_OBJ_SCRATCH = 0x060FD000
ADDR_GOURAUD_BUF = 0x060FD800
ADDR_RAMP_BUF = 0x060FD400
ADDR_SPR_DATA = 0x060FB000

MODEL_GROUPS = [
    ("0NIGHTS", os.path.join(FILES_DIR, "0NIGHTS"), 0x06004000),
    ("PCOMH", os.path.join(PRS_DIR, "PCOMH.BIN"), 0x06080000),
    ("MCOMH", os.path.join(PRS_DIR, "MCOMH.BIN"), 0x06080000),
] + [
    (f"RD{i}PH", os.path.join(PRS_DIR, f"RD{i}PH.BIN"), 0x06098000)
    for i in range(1, 8)
] + [
    (f"RD{i}MH", os.path.join(PRS_DIR, f"RD{i}MH.BIN"), 0x06086000)
    for i in range(1, 8)
]

NUM_TEX_ENTRIES = 512
NUM_DYN_SLOTS = 64

HARNESS_C = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mtx.h"
#include "model.h"
#include "sprite.h"
#include "vdp1_cmd.h"

#define MAX_CMDS 2048

static struct vdp1_cmd g_cmds[MAX_CMDS];
static int32_t g_next[MAX_CMDS];
static uint16_t g_order[MAX_CMDS];
static struct tex_entry g_model_tex[512];
static struct tex_entry g_spr_tex[512];
static struct dyn_tex_slot g_dyn_tex[64];

static void init_test_tables(void)
{
    for (uint32_t i = 0; i < 512; i++) {
        g_model_tex[i].srca = (uint16_t)(0x1000u + i * 8u);
        uint32_t w8 = (i % 7u) + 1u;
        uint32_t h = ((i * 5u) % 56u) + 8u;
        g_model_tex[i].size = (uint16_t)((w8 << 8) | h);
        g_model_tex[i].colr = (uint16_t)(0x8000u + (i & 0x3FFu) * 4u);
        g_model_tex[i].pad = 0;

        g_spr_tex[i].srca = (uint16_t)(0x2000u + i * 8u);
        g_spr_tex[i].size = (uint16_t)((w8 << 8) | h);
        g_spr_tex[i].colr = (uint16_t)(0x4000u + (i & 0x1FFu) * 4u);
        g_spr_tex[i].pad = 0;
    }
    for (uint32_t i = 0; i < 64; i++) {
        g_dyn_tex[i].tex_id = (uint16_t)((i == 0) ? 0u : ((i % 200u) + 1u));
        g_dyn_tex[i].ctrl_or = (uint16_t)((i & 3u) << 4);
    }
}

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

static void write_zsort_result(FILE *fout, struct vdp1_zsort_list *zl,
                               uint16_t extra_flags, uint16_t extra_parity)
{
    uint32_t end_slot = zl->base_slot + zl->count;
    uint32_t linked_n = vdp1_zsort_end(zl, g_order, end_slot);
    uint32_t hdr[4] = {
        zl->count,
        linked_n,
        (uint32_t)(uint16_t)zl->vdp1_left,
        ((uint32_t)extra_flags << 16) | (uint32_t)extra_parity
    };
    fwrite(hdr, 4, 4, fout);
    for (uint32_t i = 0; i < linked_n; i++) {
        const struct vdp1_cmd *c = &zl->cmds[g_order[i]];
        uint16_t words[16] = {
            c->ctrl, c->link, c->pmod, c->colr,
            c->srca, c->size, (uint16_t)c->xa, (uint16_t)c->ya,
            (uint16_t)c->xb, (uint16_t)c->yb, (uint16_t)c->xc, (uint16_t)c->yc,
            (uint16_t)c->xd, (uint16_t)c->yd, c->grda, c->dummy
        };
        fwrite(words, 2, 16, fout);
    }
}

/* Mode 1: mtx + lighting test */
static int run_mtx_mode(FILE *fin, FILE *fout, const uint8_t *nights)
{
    uint32_t n_cases = 0;
    if (fread(&n_cases, 4, 1, fin) != 1) return 10;
    uint16_t ramp[64];
    for (int i = 0; i < 64; i++) ramp[i] = (uint16_t)(0x8000u | (i * 513u));

    for (uint32_t c = 0; c < n_cases; c++) {
        int32_t p[20];
        if (fread(p, 4, 20, fin) != 20) return 11;
        struct mtx_stack ms;
        mtx_init(&ms);
        mtx_push(&ms);
        mtx_translate(&ms, p[0], p[1], p[2]);
        mtx_rot_y(&ms, (int16_t)p[3]);
        mtx_rot_x(&ms, (int16_t)p[4]);
        mtx_rot_z(&ms, (int16_t)p[5]);
        mtx_scale(&ms, p[6], p[7], p[8]);

        struct vec3 pts[4], xpts[4];
        for (int k = 0; k < 4; k++) {
            pts[k].x = p[9 + k * 2];
            pts[k].y = p[10 + k * 2];
            pts[k].z = p[9 + k * 2] ^ p[10 + k * 2];
        }
        mtx_transform_points(&ms, pts, xpts, 4);

        struct light_state lt;
        light_set_dir(&lt, ramp, p[17], p[18], p[19], p[6], (int16_t)p[3], (int16_t)p[4]);

        /* Shade NiGHTS part 0 (0x06052BCC in 0NIGHTS) */
        uint32_t mod_ofs = 0x06052BCCu - 0x06004000u;
        const uint8_t *mh = nights + mod_ofs;
        uint32_t npts = ((uint32_t)mh[4]<<24)|((uint32_t)mh[5]<<16)|((uint32_t)mh[6]<<8)|mh[7];
        uint32_t poly_a = ((uint32_t)mh[8]<<24)|((uint32_t)mh[9]<<16)|((uint32_t)mh[10]<<8)|mh[11];
        uint32_t npolys = ((uint32_t)mh[12]<<24)|((uint32_t)mh[13]<<16)|((uint32_t)mh[14]<<8)|mh[15];
        uint32_t norm_a = ((uint32_t)mh[20]<<24)|((uint32_t)mh[21]<<16)|((uint32_t)mh[22]<<8)|mh[23];
        uint16_t gouraud[256];
        uint32_t nw = light_shade_model_be(&ms, &lt,
            nights + (norm_a - 0x06004000u), npts,
            nights + (poly_a - 0x06004000u), npolys, gouraud);

        fwrite(mtx_top_const(&ms)->m, 4, 12, fout);
        fwrite(xpts, 4, 12, fout);
        fwrite(lt.dir, 4, 3, fout);
        fwrite(&nw, 4, 1, fout);
        fwrite(gouraud, 2, nw, fout);
    }
    return 0;
}

/* Mode 2: batch model test for one binary file */
static int run_model_mode(FILE *fin, FILE *fout, const uint8_t *bin, uint32_t base_addr)
{
    uint32_t n_cases = 0;
    if (fread(&n_cases, 4, 1, fin) != 1) return 20;

    for (uint32_t c = 0; c < n_cases; c++) {
        int32_t p[24];
        if (fread(p, 4, 24, fin) != 24) return 21;
        uint32_t mod_addr = (uint32_t)p[0];
        uint32_t kind = (uint32_t)p[1]; /* 0=poly_draw_model, 1=poly_draw_model_color, 2=rev */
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

        struct mtx_stack ms;
        mtx_init(&ms);
        mtx_translate(&ms, p[2], p[3], p[4]);
        mtx_rot_y(&ms, (int16_t)p[5]);
        mtx_rot_x(&ms, (int16_t)p[6]);
        mtx_rot_z(&ms, (int16_t)p[7]);
        mtx_scale(&ms, p[8], p[8], p[8]);

        struct model_render_ctx ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.focal = (int16_t)p[9];
        ctx.far_clip_obj = p[10];
        ctx.far_clip = p[11];
        ctx.fog_near = (int16_t)p[12];
        ctx.fog_scale = (int16_t)p[13];
        ctx.fog_r = (uint16_t)(p[14] & 31);
        ctx.fog_g = (uint16_t)(p[14] & (31 << 5));
        ctx.fog_b = (uint16_t)(p[14] & (31 << 10));
        ctx.stage = (uint8_t)p[15];
        ctx.aspect_mode = (uint8_t)p[16];
        ctx.tick_count = (uint32_t)p[17];
        ctx.cull_parity = (uint16_t)p[18];
        ctx.model_tex_table = g_model_tex;
        ctx.model_tex_count = 512;
        ctx.dyn_tex_slots = g_dyn_tex;
        ctx.dyn_tex_count = 64;

        struct model_obj_params obj;
        obj.scale_4 = (int16_t)p[19];
        obj.scale_16 = (int16_t)p[20];
        obj.gouraud_base = (uint16_t)p[21];
        obj.flags_30 = (uint16_t)p[22];

        int16_t vdp1_left = (int16_t)(p[23] & 0xFFFF);
        int32_t z_bias = (p[23] >> 16) << 16;

        struct vdp1_zsort_list zl;
        vdp1_zsort_begin(&zl, g_cmds, g_next, MAX_CMDS, vdp1_left, 0, 3);

        if (kind == 0) {
            poly_draw_model(&ctx, &ms, &zl, &obj, &mr, z_bias, 0);
        } else if (kind == 1) {
            poly_draw_model_color(&ctx, &ms, &zl, &obj, &mr, 0);
        } else {
            poly_draw_model(&ctx, &ms, &zl, &obj, &mr, 0, 1);
        }
        write_zsort_result(fout, &zl, obj.flags_30, ctx.cull_parity);
    }
    return 0;
}

/* Mode 3: sprite test (all 5 paths) */
static int run_sprite_mode(FILE *fin, FILE *fout)
{
    uint32_t n_cases = 0;
    if (fread(&n_cases, 4, 1, fin) != 1) return 30;

    for (uint32_t c = 0; c < n_cases; c++) {
        uint32_t path_kind = 0, blob_len = 0;
        if (fread(&path_kind, 4, 1, fin) != 1) return 31;
        int32_t p[16];
        if (fread(p, 4, 16, fin) != 16) return 32;
        if (fread(&blob_len, 4, 1, fin) != 1) return 33;
        uint8_t *blob = malloc(blob_len ? blob_len : 1);
        if (blob_len && fread(blob, 1, blob_len, fin) != blob_len) { free(blob); return 34; }

        struct model_render_ctx mctx;
        memset(&mctx, 0, sizeof(mctx));
        mctx.focal = 0x100;
        mctx.far_clip_obj = 0x03000000;
        mctx.far_clip = 0x03000000;
        mctx.fog_near = 0x140;
        mctx.fog_scale = 0x555;
        mctx.aspect_mode = (uint8_t)p[14];
        mctx.cull_parity = (uint16_t)p[15];

        struct spr_render_ctx sctx;
        memset(&sctx, 0, sizeof(sctx));
        sctx.mctx = &mctx;
        sctx.spr_tex_table = g_spr_tex;
        sctx.spr_tex_count = 512;

        struct vdp1_zsort_list zl;
        vdp1_zsort_begin(&zl, g_cmds, g_next, MAX_CMDS, (int16_t)p[13], 0, 3);

        uint16_t out_flags = 0;
        if (path_kind == 0 || path_kind == 1 || path_kind == 2) {
            struct spr_obj_params obj;
            memset(&obj, 0, sizeof(obj));
            obj.colr_or_pal = (uint16_t)p[0];
            obj.frame_idx = (uint16_t)p[1];
            obj.scale_x = (int16_t)p[2];
            obj.scale_y = (uint16_t)p[3];
            obj.angle = (int16_t)p[4];
            obj.gouraud_base = (uint16_t)p[5];
            obj.flags_30 = (uint16_t)p[6];
            obj.x = p[7];
            obj.y = p[8];
            obj.z = p[9];
            obj.frame_tbl = blob;
            obj.quad_pts = blob + p[10];

            if (path_kind == 0) {
                spr_draw_obj(&sctx, &zl, &obj, 0x0100u);
            } else {
                struct mtx_stack ms;
                mtx_init(&ms);
                mtx_translate(&ms, obj.x, obj.y, obj.z);
                if (path_kind == 1) {
                    spr_draw_billboard(&sctx, &ms, &zl, &obj);
                } else {
                    spr_draw_billboard_unscaled(&sctx, &ms, &zl, &obj);
                }
            }
            out_flags = obj.flags_30;
        } else {
            /* path_kind == 3: spr_draw_2d, path_kind == 4: spr_draw_list */
            uint32_t n_desc = (uint32_t)p[0];
            uint32_t n_ent = (uint32_t)p[1];
            uint32_t srca_base = (uint32_t)p[2];
            int32_t fixed_z = p[3];
            struct spr_2d_desc descs[32];
            struct spr_2d_entry ents[32];
            for (uint32_t i = 0; i < n_desc; i++) {
                const uint8_t *q = blob + i * 16;
                descs[i].colr_base = (uint16_t)(((uint16_t)q[0]<<8)|q[1]);
                descs[i].pmod      = (uint16_t)(((uint16_t)q[2]<<8)|q[3]);
                descs[i].srca_ofs  = (uint16_t)(((uint16_t)q[4]<<8)|q[5]);
                descs[i].size      = (uint16_t)(((uint16_t)q[6]<<8)|q[7]);
            }
            const uint8_t *ebase = blob + n_desc * 16;
            for (uint32_t i = 0; i < n_ent; i++) {
                const uint8_t *q = ebase + i * 8;
                ents[i].desc_idx = (int16_t)(((uint16_t)q[0]<<8)|q[1]);
                ents[i].pal_hi   = q[2];
                ents[i].ctrl_lo  = q[3];
                ents[i].x        = (int16_t)(((uint16_t)q[4]<<8)|q[5]);
                ents[i].y        = (int16_t)(((uint16_t)q[6]<<8)|q[7]);
            }
            if (path_kind == 3) {
                spr_draw_2d(&zl, &ents[0], descs, srca_base, fixed_z);
            } else {
                spr_draw_list(&zl, ents, descs, srca_base, fixed_z);
            }
        }
        write_zsort_result(fout, &zl, out_flags, mctx.cull_parity);
        free(blob);
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 4) return 2;
    init_test_tables();
    int mode = atoi(argv[1]);
    FILE *fin = fopen(argv[2], "rb");
    FILE *fout = fopen(argv[3], "wb");
    if (!fin || !fout) return 3;

    int rc = 0;
    if (mode == 1) {
        size_t len = 0;
        uint8_t *nights = read_all(argv[4], &len);
        if (!nights) return 4;
        rc = run_mtx_mode(fin, fout, nights);
        free(nights);
    } else if (mode == 2) {
        size_t len = 0;
        uint8_t *bin = read_all(argv[4], &len);
        uint32_t base = (uint32_t)strtoul(argv[5], NULL, 0);
        if (!bin) return 4;
        rc = run_model_mode(fin, fout, bin, base);
        free(bin);
    } else if (mode == 3) {
        rc = run_sprite_mode(fin, fout);
    }
    fclose(fin);
    fclose(fout);
    return rc;
}
"""


def compile_harness(tmpdir):
    src = os.path.join(tmpdir, "model_harness.c")
    exe = os.path.join(tmpdir, "model_harness")
    with open(src, "w") as f:
        f.write(HARNESS_C)
    cmd = [
        "cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror",
        f"-I{PORT_COMMON}",
        src,
        os.path.join(PORT_COMMON, "mtx.c"),
        os.path.join(PORT_COMMON, "model.c"),
        os.path.join(PORT_COMMON, "sprite.c"),
        "-o", exe,
    ]
    subprocess.run(cmd, check=True)
    return exe


def find_dyn_tex_addr():
    """Read dyn_texture_slots address from asm/game/0601F068.s symbol table."""
    sym_path = os.path.join(ROOT, "config", "usa", "symbols")
    for fn in os.listdir(sym_path):
        if not fn.endswith(".txt"):
            continue
        with open(os.path.join(sym_path, fn)) as f:
            for line in f:
                if line.startswith("dyn_texture_slots"):
                    return int(line.split("=")[1].split(";")[0].strip(), 0)
    raise RuntimeError("dyn_texture_slots symbol not found")


DYN_TEX_ADDR = find_dyn_tex_addr()


def init_test_tables_sh2(sys_s):
    for i in range(NUM_TEX_ENTRIES):
        srca = 0x1000 + i * 8
        w8 = (i % 7) + 1
        h = ((i * 5) % 56) + 8
        size = (w8 << 8) | h
        colr = 0x8000 + (i & 0x3FF) * 4
        sys_s.mem.w16(ADDR_MODEL_TEX_TBL + i * 8 + 0, srca)
        sys_s.mem.w16(ADDR_MODEL_TEX_TBL + i * 8 + 2, size)
        sys_s.mem.w16(ADDR_MODEL_TEX_TBL + i * 8 + 4, colr)
        sys_s.mem.w16(ADDR_MODEL_TEX_TBL + i * 8 + 6, 0)

        srca_s = 0x2000 + i * 8
        colr_s = 0x4000 + (i & 0x1FF) * 4
        sys_s.mem.w16(ADDR_SPR_TEX_TBL + i * 8 + 0, srca_s)
        sys_s.mem.w16(ADDR_SPR_TEX_TBL + i * 8 + 2, size)
        sys_s.mem.w16(ADDR_SPR_TEX_TBL + i * 8 + 4, colr_s)
        sys_s.mem.w16(ADDR_SPR_TEX_TBL + i * 8 + 6, 0)

    for i in range(NUM_DYN_SLOTS):
        tid = 0 if i == 0 else ((i % 200) + 1)
        cor = (i & 3) << 4
        sys_s.mem.w16(DYN_TEX_ADDR + i * 4 + 0, tid)
        sys_s.mem.w16(DYN_TEX_ADDR + i * 4 + 2, cor)


class SH2Runner:
    """Convenience wrapper around SaturnSys providing .mem and .call()."""

    def __init__(self):
        self.sys = SaturnSys()
        self.sys.load_prog()
        self.sys.gbr = ADDR_GBR
        self.mem = self

    def r16(self, a):
        return self.sys.rd(a, 2)

    def r32(self, a):
        return self.sys.rd(a, 4)

    def w8(self, a, v):
        self.sys.wr(a, 1, v & 0xFF)

    def w16(self, a, v):
        self.sys.wr(a, 2, v & 0xFFFF)

    def w32(self, a, v):
        self.sys.wr(a, 4, v & 0xFFFFFFFF)

    def write(self, a, data):
        buf, off = self.sys._resolve_ram(a)
        buf[off:off + len(data)] = data
        if buf is self.sys.hwram:
            self.sys.cache.clear()

    def call(self, entry, max_steps=500000, **regs):
        for k, v in regs.items():
            idx = int(k[1:])
            self.sys.r[idx] = v & 0xFFFFFFFF
        self.sys.limit = max_steps
        self.sys.r[15] = 0x060FFC00 - 0x400
        self.sys.run(entry)


def setup_sh2_base():
    sys_s = SH2Runner()
    # Mark both slave job slots busy so poly_draw_model[_color] runs on master (list 0)
    sys_s.mem.w16(ADDR_GBR + 0x36, 0xFFFF)
    init_test_tables_sh2(sys_s)
    return sys_s


def sh2_set_aspect(sys_s, mode):
    sys_s.mem.w8(ADDR_ASPECT_MODE, mode)
    sys_s.call(ADDR_ASPECT_PATCH, r2=ADDR_ASPECT_TABLE, max_steps=5000)


def sh2_begin_list0(sys_s, vdp1_left, two_player=0):
    # Clear 512 buckets for list 0 (0x1000 bytes) and command buffer
    sys_s.mem.write(ADDR_ZSORT_BUCKETS0, b"\x00" * (512 * 8))
    sys_s.mem.write(ADDR_ZSORT_BUCKETS1, b"\x00" * (512 * 8))
    sys_s.mem.write(ADDR_LIST0_BASE, b"\x00" * (800 * 32))
    sys_s.mem.w32(ADDR_GBR + 808, ADDR_LIST0_BASE)
    sys_s.mem.w32(ADDR_GBR + 92, ADDR_LIST0_BASE + 3 * 32)
    sys_s.mem.w16(ADDR_GBR + 72, vdp1_left & 0xFFFF)
    sys_s.mem.w8(ADDR_GBR + 60, two_player)
    # Local coord header at slot 2
    sys_s.mem.w16(ADDR_LIST0_BASE + 64, 0x100A)
    sys_s.mem.w16(ADDR_LIST0_BASE + 66, 0)


def sh2_read_list0(sys_s):
    wp0 = sys_s.mem.r32(ADDR_GBR + 92)
    count = (wp0 - (ADDR_LIST0_BASE + 3 * 32)) // 32
    vdp1_left = sys_s.mem.r16(ADDR_GBR + 72)

    # Walk buckets 511..0 matching vdp1_cmdlist_end
    # Note: we also verify CMDLINK produced by vdp1_zsort_insert + bucket chaining
    end_slot = 3 + count
    ordered_addrs = []
    for b in range(511, -1, -1):
        head = sys_s.mem.r32(ADDR_ZSORT_BUCKETS0 + b * 8)
        if head == 0:
            continue
        cur = head
        while True:
            ordered_addrs.append(cur)
            lnk = sys_s.mem.r16(cur + 2)
            if lnk == 0:
                break
            cur = ADDR_LIST0_BASE + (lnk << 3)

    # Compute final linked CMDLINKs as vdp1_cmdlist_end does
    cmds = []
    for i, addr in enumerate(ordered_addrs):
        words = [sys_s.mem.r16(addr + k * 2) for k in range(16)]
        if i + 1 < len(ordered_addrs):
            words[1] = (ordered_addrs[i + 1] - ADDR_LIST0_BASE) >> 3
        else:
            words[1] = end_slot * 4
        cmds.append(tuple(words))
    return count, len(cmds), vdp1_left, cmds


def read_c_zsort_result(f):
    count, linked_n, vdp1_left, extra = struct.unpack("<4I", f.read(16))
    cmds = []
    for _ in range(linked_n):
        cmds.append(struct.unpack("<16H", f.read(32)))
    return count, linked_n, vdp1_left, (extra >> 16) & 0xFFFF, extra & 0xFFFF, cmds


def scan_models(data, base):
    found = []
    seen = set()
    for off in range(0, len(data) - 20, 4):
        pts, npts, polys, npolys, attrs = struct.unpack_from(">5I", data, off)
        if not (1 <= npts <= 2000 and 1 <= npolys <= 2000):
            continue
        if not (base <= pts < base + len(data) and base <= polys < base + len(data) and base <= attrs < base + len(data)):
            continue
        po, lyo, ao = pts - base, polys - base, attrs - base
        if po + npts * 12 > len(data) or lyo + npolys * 8 > len(data) or ao + npolys * 16 > len(data):
            continue
        ok = True
        for i in range(npolys):
            v0, v1, v2, v3 = struct.unpack_from(">4h", data, lyo + i * 8)
            if v0 < 0:
                if v1 < 0 or (v1 & 7) or v1 >= npts * 8:
                    ok = False
                    break
            else:
                if (v0 & 7) or v0 >= npts * 8:
                    ok = False
                    break
                if v1 < 0 or (v1 & 7) or v1 >= npts * 8:
                    ok = False
                    break
                vv2 = (-v2 - 8) if v2 < 0 else v2
                if vv2 < 0 or (vv2 & 7) or vv2 >= npts * 8:
                    ok = False
                    break
                if v3 < 0 or (v3 & 7) or v3 >= npts * 8:
                    ok = False
                    break
        if ok and (pts, polys, attrs) not in seen:
            seen.add((pts, polys, attrs))
            # Detect 12-byte bounding header (positive radius + 8 zero bytes)
            r0, r1, r2 = struct.unpack_from(">3i", data, po)
            has_bsphere = (r0 > 0 and r1 == 0 and r2 == 0 and po + (npts + 1) * 12 <= len(data))
            found.append((base + off, npts, npolys, has_bsphere))
    return found


def test_mtx_and_lighting(exe, tmpdir):
    rng = random.Random(0x4D545801)
    n_cases = 50
    cases = []
    for _ in range(n_cases):
        tx = rng.randint(-500 << 16, 500 << 16)
        ty = rng.randint(-500 << 16, 500 << 16)
        tz = rng.randint(64 << 16, 400 << 16)
        ry = rng.randint(-32768, 32767)
        rx = rng.randint(-32768, 32767)
        rz = rng.randint(-32768, 32767)
        sx = rng.choice([0x10000, 0x08000, 0x18000, 0x20000, rng.randint(0x4000, 0x30000)])
        sy = rng.choice([0x10000, 0x08000, 0x18000, rng.randint(0x4000, 0x30000)])
        sz = rng.choice([0x10000, 0x08000, 0x18000, rng.randint(0x4000, 0x30000)])
        pts = [rng.randint(-100 << 16, 100 << 16) for _ in range(8)]
        lx = rng.randint(-0x10000, 0x10000)
        ly = rng.randint(-0x10000, 0x10000)
        lz = rng.randint(-0x10000, 0x10000)
        cases.append([tx, ty, tz, ry, rx, rz, sx, sy, sz] + pts + [lx, ly, lz])

    fin_p = os.path.join(tmpdir, "mtx_in.bin")
    fout_p = os.path.join(tmpdir, "mtx_out.bin")
    with open(fin_p, "wb") as f:
        f.write(struct.pack("<I", n_cases))
        for p in cases:
            f.write(struct.pack("<20i", *p))
    subprocess.run([exe, "1", fin_p, fout_p, os.path.join(FILES_DIR, "0NIGHTS")], check=True)

    sys_s = setup_sh2_base()
    # Write ramp to ADDR_RAMP_BUF
    for i in range(64):
        sys_s.mem.w16(ADDR_RAMP_BUF + i * 2, 0x8000 | (i * 513))

    passed = 0
    with open(fout_p, "rb") as f:
        for idx, p in enumerate(cases):
            c_mtx = struct.unpack("<12i", f.read(48))
            c_pts = struct.unpack("<12i", f.read(48))
            c_ldir = struct.unpack("<3i", f.read(12))
            c_nw = struct.unpack("<I", f.read(4))[0]
            c_gour = struct.unpack(f"<{c_nw}H", f.read(c_nw * 2))

            sys_s.call(ADDR_MTX_INIT)
            sys_s.call(ADDR_MTX_PUSH)
            sys_s.call(ADDR_MTX_TRANSLATE, r4=p[0], r5=p[1], r6=p[2])
            sys_s.call(ADDR_MTX_ROT_Y, r0=p[3] & 0xFFFF)
            sys_s.call(ADDR_MTX_ROT_X, r0=p[4] & 0xFFFF)
            sys_s.call(ADDR_MTX_ROT_Z, r0=p[5] & 0xFFFF)
            sys_s.call(ADDR_MTX_SCALE, r4=p[6], r5=p[7], r6=p[8])

            mtx_ptr = sys_s.mem.r32(ADDR_GBR + 120)
            s_mtx = tuple(struct.unpack(">i", struct.pack(">I", sys_s.mem.r32(mtx_ptr + k * 4)))[0] for k in range(12))
            assert s_mtx == c_mtx, f"mtx mismatch case {idx}: sh2={s_mtx} c={c_mtx}"

            src_a = ADDR_SPR_DATA
            dst_a = ADDR_SPR_DATA + 0x100
            for k in range(4):
                vx, vy = p[9 + k * 2], p[10 + k * 2]
                vz = vx ^ vy
                sys_s.mem.w32(src_a + k * 12 + 0, vx & 0xFFFFFFFF)
                sys_s.mem.w32(src_a + k * 12 + 4, vy & 0xFFFFFFFF)
                sys_s.mem.w32(src_a + k * 12 + 8, vz & 0xFFFFFFFF)
            sys_s.call(ADDR_MTX_XFORM_PTS, r9=4, r10=src_a, r11=dst_a)
            s_pts = tuple(struct.unpack(">i", struct.pack(">I", sys_s.mem.r32(dst_a + k * 4)))[0] for k in range(12))
            assert s_pts == c_pts, f"xform_pts mismatch case {idx}: sh2={s_pts} c={c_pts}"

            sys_s.mem.w16(ADDR_GBR + 0xC2, p[3] & 0xFFFF)  # cam_yaw
            sys_s.mem.w16(ADDR_GBR + 0xC0, p[4] & 0xFFFF)  # cam_pitch
            sys_s.call(ADDR_LIGHT_SET_DIR, r4=p[6], r5=p[17], r6=p[18], r7=p[19], r8=ADDR_RAMP_BUF)
            s_ldir = tuple(struct.unpack(">i", struct.pack(">I", sys_s.mem.r32(ADDR_LIGHT_STRUCT + 4 + k * 4)))[0] for k in range(3))
            assert s_ldir == c_ldir, f"light_dir mismatch case {idx}: sh2={s_ldir} c={c_ldir}"

            sys_s.mem.w32(ADDR_GBR + 0x70, ADDR_GOURAUD_BUF)
            sys_s.call(ADDR_LIGHT_SHADE, r2=0x06052BCC)
            s_gour = tuple(sys_s.mem.r16(ADDR_GOURAUD_BUF + k * 2) for k in range(c_nw))
            assert s_gour == c_gour, f"light_shade mismatch case {idx}: sh2={s_gour[:8]} c={c_gour[:8]}"
            passed += 1
    return passed, n_cases


def run_model_group_worker(args):
    group_name, bin_path, base_addr, exe, tmpdir, n_rand = args
    t0 = time.time()
    data = open(bin_path, "rb").read()
    models = scan_models(data, base_addr)
    rng = random.Random(hash(group_name) & 0xFFFFFFFF)

    cases = []
    for mi, (maddr, npts, npolys, has_bsphere) in enumerate(models):
        # >=3 random transforms per model
        for t in range(n_rand):
            tx = rng.randint(-120 << 16, 120 << 16)
            ty = rng.randint(-80 << 16, 80 << 16)
            tz = rng.randint(60 << 16, 480 << 16)
            ry = rng.randint(-32768, 32767)
            rx = rng.randint(-32768, 32767)
            rz = rng.randint(-32768, 32767)
            sc = rng.choice([0x10000, 0x0C000, 0x14000])
            kind = 1 if (has_bsphere and t == 0) else (2 if (not has_bsphere and t == 2 and (mi & 3) == 0) else 0)
            aspect = (mi + t) % 3
            stage = 13 if ((mi + t) % 11 == 0) else (mi % 12)
            fog_col = rng.randint(0, 0x7FFF)
            tick = rng.randint(0, 100)
            parity = rng.randint(0, 1)
            scale4 = 0x0100 if kind == 1 else rng.randint(0x80, 0x200)
            scale16 = rng.randint(0x80, 0x200)
            gbase = rng.randint(0, 0x7FFF)
            flags30 = (0x8000 | (tick >> 1 & 1) << 8) if (kind == 1 and (mi & 1)) else 0
            vdp1_left = 758
            z_bias = (rng.randint(-4, 4) << 16) if (kind == 0 and t == 1) else 0
            p23 = (z_bias & 0xFFFF0000) | (vdp1_left & 0xFFFF)
            if p23 >= 0x80000000:
                p23 -= 0x100000000
            cases.append([
                maddr, kind, tx, ty, tz, ry, rx, rz, sc,
                0x100, 0x03000000, 0x03000000, 0x140, 0x555, fog_col, stage, aspect,
                tick, parity, scale4, scale16, gbase, flags30, p23
            ])

        # Edge cases on first 3 models of each group:
        # near-plane straddle, behind-camera, off-screen, far-clip, budget cap
        if mi < 3:
            edge_specs = [
                (0, 0, 34 << 16, 758),          # near-plane straddle
                (0, 0, -50 << 16, 758),         # behind camera
                (600 << 16, 400 << 16, 120 << 16, 758),  # off-screen
                (0, 0, 780 << 16, 758),         # far-clip
                (0, 0, 150 << 16, 5),           # budget cap exhaustion
            ]
            for ex, ey, ez, eleft in edge_specs:
                kind = 1 if has_bsphere else 0
                flags30 = 0x8000 if kind == 1 else 0
                cases.append([
                    maddr, kind, ex, ey, ez, 0x1234, 0x0456, 0x0789, 0x10000,
                    0x100, 0x03000000, 0x03000000, 0x140, 0x555, 0x4210, 0, 0,
                    0, 0, 0x0100, 0x0100, 0x1000, flags30, eleft & 0xFFFF
                ])

    fin_p = os.path.join(tmpdir, f"mod_{group_name}_in.bin")
    fout_p = os.path.join(tmpdir, f"mod_{group_name}_out.bin")
    with open(fin_p, "wb") as f:
        f.write(struct.pack("<I", len(cases)))
        for p in cases:
            f.write(struct.pack("<24i", *p))
    subprocess.run([exe, "2", fin_p, fout_p, bin_path, hex(base_addr)], check=True)

    sys_s = setup_sh2_base()
    if group_name != "0NIGHTS":
        sys_s.mem.write(base_addr, data)

    passed = 0
    total_cmds = 0
    last_aspect = -1
    with open(fout_p, "rb") as f:
        for idx, p in enumerate(cases):
            c_cnt, c_ln, c_left, c_f30, c_par, c_cmds = read_c_zsort_result(f)

            maddr, kind = p[0], p[1]
            aspect = p[16]
            if aspect != last_aspect:
                sh2_set_aspect(sys_s, aspect)
                last_aspect = aspect

            sys_s.call(ADDR_MTX_INIT)
            sys_s.call(ADDR_MTX_TRANSLATE, r4=p[2], r5=p[3], r6=p[4])
            sys_s.call(ADDR_MTX_ROT_Y, r0=p[5] & 0xFFFF)
            sys_s.call(ADDR_MTX_ROT_X, r0=p[6] & 0xFFFF)
            sys_s.call(ADDR_MTX_ROT_Z, r0=p[7] & 0xFFFF)
            sys_s.call(ADDR_MTX_SCALE, r4=p[8], r5=p[8], r6=p[8])

            sys_s.mem.w16(ADDR_GBR + 190, p[9] & 0xFFFF)
            sys_s.mem.w32(ADDR_GBR + 784, p[10] & 0xFFFFFFFF)
            sys_s.mem.w32(ADDR_GBR + 788, p[11] & 0xFFFFFFFF)
            sys_s.mem.w16(ADDR_GBR + 136, p[12] & 0xFFFF)
            sys_s.mem.w16(ADDR_GBR + 138, p[13] & 0xFFFF)
            sys_s.mem.w16(ADDR_GBR + 142, p[14] & 31)
            sys_s.mem.w16(ADDR_GBR + 144, p[14] & (31 << 5))
            sys_s.mem.w16(ADDR_GBR + 146, p[14] & (31 << 10))
            sys_s.mem.w8(ADDR_GBR + 20, p[15] & 0xFF)
            sys_s.mem.w32(ADDR_GBR + 12, p[17] & 0xFFFFFFFF)
            sys_s.mem.w16(ADDR_GBR + 68, p[18] & 0xFFFF)

            sys_s.mem.w16(ADDR_OBJ_SCRATCH + 4, p[19] & 0xFFFF)
            sys_s.mem.w16(ADDR_OBJ_SCRATCH + 16, p[20] & 0xFFFF)
            sys_s.mem.w16(ADDR_OBJ_SCRATCH + 28, p[21] & 0xFFFF)
            sys_s.mem.w16(ADDR_OBJ_SCRATCH + 30, p[22] & 0xFFFF)

            vdp1_left = p[23] & 0xFFFF
            z_bias = (p[23] >> 16) << 16
            sh2_begin_list0(sys_s, vdp1_left)

            if kind == 0:
                if z_bias != 0:
                    sys_s.call(ADDR_POLY_DRAW_BIAS, r1=ADDR_OBJ_SCRATCH, r2=maddr, r6=z_bias & 0xFFFFFFFF, max_steps=500000)
                else:
                    sys_s.call(ADDR_POLY_DRAW, r1=ADDR_OBJ_SCRATCH, r2=maddr, max_steps=500000)
            elif kind == 1:
                sys_s.call(ADDR_POLY_DRAW_COLOR, r1=ADDR_OBJ_SCRATCH, r2=maddr, max_steps=500000)
            else:
                sys_s.call(ADDR_POLY_DRAW_REV, r1=ADDR_OBJ_SCRATCH, r2=maddr, max_steps=500000)

            s_cnt, s_ln, s_left, s_cmds = sh2_read_list0(sys_s)
            s_f30 = sys_s.mem.r16(ADDR_OBJ_SCRATCH + 30)
            s_par = sys_s.mem.r16(ADDR_GBR + 68)

            if (s_cnt, s_ln, s_left, s_f30, s_par, s_cmds) != (c_cnt, c_ln, c_left, c_f30, c_par, c_cmds):
                # Find first differing command for clear diagnostics
                diff = f"hdr sh2=({s_cnt},{s_ln},{s_left},0x{s_f30:04X},{s_par}) c=({c_cnt},{c_ln},{c_left},0x{c_f30:04X},{c_par})"
                for k in range(min(len(s_cmds), len(c_cmds))):
                    if s_cmds[k] != c_cmds[k]:
                        diff += f"\n  cmd[{k}] sh2={[hex(w) for w in s_cmds[k]]}\n  cmd[{k}] c  ={[hex(w) for w in c_cmds[k]]}"
                        break
                raise AssertionError(f"{group_name} model 0x{maddr:08X} case {idx} (kind={kind}): {diff}")
            passed += 1
            total_cmds += s_cnt

    return group_name, len(models), passed, len(cases), total_cmds, time.time() - t0


def build_sprite_blob(rng, kinds):
    """Build a big-endian sprite frame table with 1 frame containing `kinds`,
    plus quad_pts at the end."""
    # Frame 0 offset = 2 bytes
    buf = bytearray(struct.pack(">h", 2))
    for k in kinds:
        tex_id = rng.randint(1, 200)
        ox = rng.randint(-40, 40)
        oy = rng.randint(-40, 40)
        pmod = rng.choice([0x00C0, 0x00C8, 0x08C8, 0x0080])
        pal_mode = rng.choice([0, 1])
        ctrl_b = (rng.choice([0, 0x10, 0x20, 0x30]) | k) & 0xFF
        pang = rng.randint(-32768, 32767)
        x0, y0 = rng.randint(-30, -2), rng.randint(-30, -2)
        x1, y1 = rng.randint(2, 30), rng.randint(2, 30)
        buf += struct.pack(">hhhHBBhhhhh", tex_id, ox, oy, pmod, pal_mode, ctrl_b, pang, x0, y0, x1, y1)
    # Terminator (tex_id = -1)
    buf += struct.pack(">h", -1)
    quad_ofs = len(buf)
    # Append enough 6-byte quad points for up to 8 parts * 4 corners
    for _ in range(32):
        buf += struct.pack(">hhh", rng.randint(-64, 64), rng.randint(-64, 64), rng.randint(0x40, 0x200))
    return bytes(buf), quad_ofs


def test_sprites(exe, tmpdir):
    rng = random.Random(0x53505201)
    cases = []

    # 1. spr_draw_obj across all 5 geometry kinds + H-flip + budget cap
    # Note: type 3 (func_060206A8) clobbers r7 (quad_pts), so types 2/4 precede type 3.
    for i in range(25):
        kinds = [0, 1, 2, 4, 3] if i < 10 else [rng.choice([0, 1, 3]) for _ in range(rng.randint(1, 4))]
        blob, qofs = build_sprite_blob(rng, kinds)
        p = [
            rng.randint(0, 31),          # colr_or_pal
            0,                           # frame_idx
            rng.randint(0x40, 0x280),    # scale_x
            0x0100,                      # scale_y
            rng.randint(-32768, 32767),  # angle
            rng.randint(0, 0x7FFF),      # gouraud_base
            (0x4000 if (i & 1) else 0),  # flags_30 (H-flip toggle)
            rng.randint(-50, 350) << 16, # x
            rng.randint(-50, 220) << 16, # y
            rng.randint(60, 600) << 16,  # z
            qofs,                        # quad_ofs
            0, 0,
            (3 if i == 24 else 758),     # vdp1_left (test budget cap)
            i % 3,                       # aspect
            0,                           # parity
        ]
        cases.append((0, p, blob))

    # 2. spr_draw_billboard & 3. spr_draw_billboard_unscaled (visible + culled + aspect)
    for path_kind in (1, 2):
        for i in range(20):
            kinds = [0, 1, 2, 4, 3] if i < 6 else [rng.choice([0, 1, 3]) for _ in range(2)]
            blob, qofs = build_sprite_blob(rng, kinds)
            if i == 17:
                tx, ty, tz = 0, 0, 10 << 16       # near cull
            elif i == 18:
                tx, ty, tz = 0, 0, 800 << 16      # far cull
            elif i == 19:
                tx, ty, tz = 500 << 16, 0, 100 << 16  # frustum X cull
            else:
                tx = rng.randint(-80, 80) << 16
                ty = rng.randint(-60, 60) << 16
                tz = rng.randint(50, 500) << 16
            p = [
                rng.randint(0, 31), 0, rng.randint(0x80, 0x200), 0x0100,
                rng.randint(-32768, 32767), rng.randint(0, 0x7FFF),
                (0x4000 if (i & 1) else 0), tx, ty, tz, qofs, 0, 0, 758, i % 3, i & 1
            ]
            cases.append((path_kind, p, blob))

    # 4. spr_draw_2d & 5. spr_draw_list
    for path_kind in (3, 4):
        for i in range(15):
            n_desc = 8
            n_ent = 1 if path_kind == 3 else rng.randint(2, 10)
            blob = bytearray()
            for d in range(n_desc):
                blob += struct.pack(">HHHH8x", rng.randint(0, 0x7FFF), rng.choice([0x0080, 0x00C8, 0x0000]),
                                    rng.randint(0, 0x1000), ((d + 1) << 8) | 16)
            for e in range(n_ent):
                pal_hi = 0x85 if (i == 0 and e == 0) else rng.randint(0, 255)
                ctrl_lo = rng.choice([0x00, 0x10, 0x20, 0x30])
                blob += struct.pack(">hBBhh", rng.randint(0, n_desc - 1), pal_hi, ctrl_lo,
                                    rng.randint(-20, 360), rng.randint(-20, 240))
            if path_kind == 4:
                blob += struct.pack(">hBBhh", -1, 0, 0, 0, 0)
                n_ent += 1
            srca_base = rng.randint(0, 0x4000)
            fixed_z = rng.choice([0x01800000, 0x00400000, 0x02000000])
            vdp1_left = 4 if (path_kind == 4 and i == 14) else 758
            p = [n_desc, n_ent, srca_base, fixed_z, 0, 0, 0, 0, 0, 0, 0, 0, 0, vdp1_left, 0, 0]
            cases.append((path_kind, p, bytes(blob)))

    fin_p = os.path.join(tmpdir, "spr_in.bin")
    fout_p = os.path.join(tmpdir, "spr_out.bin")
    with open(fin_p, "wb") as f:
        f.write(struct.pack("<I", len(cases)))
        for pk, p, blob in cases:
            f.write(struct.pack("<I", pk))
            f.write(struct.pack("<16i", *p))
            f.write(struct.pack("<I", len(blob)))
            f.write(blob)
    subprocess.run([exe, "3", fin_p, fout_p], check=True)

    sys_s = setup_sh2_base()
    sys_s.mem.w16(ADDR_GBR + 190, 0x100)
    sys_s.mem.w32(ADDR_GBR + 784, 0x03000000)
    sys_s.mem.w32(ADDR_GBR + 788, 0x03000000)
    sys_s.mem.w16(ADDR_GBR + 136, 0x140)
    sys_s.mem.w16(ADDR_GBR + 138, 0x555)

    counts = {0: 0, 1: 0, 2: 0, 3: 0, 4: 0}
    last_aspect = -1
    with open(fout_p, "rb") as f:
        for idx, (pk, p, blob) in enumerate(cases):
            c_cnt, c_ln, c_left, c_f30, c_par, c_cmds = read_c_zsort_result(f)
            if p[14] != last_aspect:
                sh2_set_aspect(sys_s, p[14])
                last_aspect = p[14]
            sys_s.mem.w16(ADDR_GBR + 68, p[15] & 0xFFFF)
            sh2_begin_list0(sys_s, p[13])
            sys_s.mem.write(ADDR_SPR_DATA, blob)

            if pk in (0, 1, 2):
                sys_s.mem.w16(ADDR_OBJ_SCRATCH + 18, p[0] & 0xFFFF)
                sys_s.mem.w16(ADDR_OBJ_SCRATCH + 20, p[1] & 0xFFFF)
                sys_s.mem.w16(ADDR_OBJ_SCRATCH + 22, p[2] & 0xFFFF)
                sys_s.mem.w16(ADDR_OBJ_SCRATCH + 24, p[3] & 0xFFFF)
                sys_s.mem.w16(ADDR_OBJ_SCRATCH + 26, p[4] & 0xFFFF)
                sys_s.mem.w16(ADDR_OBJ_SCRATCH + 28, p[5] & 0xFFFF)
                sys_s.mem.w16(ADDR_OBJ_SCRATCH + 30, p[6] & 0xFFFF)
                sys_s.mem.w32(ADDR_OBJ_SCRATCH + 44, ADDR_SPR_DATA)
                sys_s.mem.w32(ADDR_OBJ_SCRATCH + 48, p[7] & 0xFFFFFFFF)
                sys_s.mem.w32(ADDR_OBJ_SCRATCH + 52, p[8] & 0xFFFFFFFF)
                sys_s.mem.w32(ADDR_OBJ_SCRATCH + 56, p[9] & 0xFFFFFFFF)
                sys_s.mem.w32(ADDR_OBJ_SCRATCH + 60, ADDR_SPR_DATA + p[10])
                if pk == 0:
                    sys_s.call(ADDR_SPR_DRAW_OBJ, r1=ADDR_OBJ_SCRATCH, max_steps=200000)
                else:
                    sys_s.call(ADDR_MTX_INIT)
                    sys_s.call(ADDR_MTX_TRANSLATE, r4=p[7], r5=p[8], r6=p[9])
                    fn = ADDR_SPR_DRAW_BB if pk == 1 else ADDR_SPR_DRAW_BB_UNSCALED
                    sys_s.call(fn, r1=ADDR_OBJ_SCRATCH, max_steps=200000)
                s_f30 = sys_s.mem.r16(ADDR_OBJ_SCRATCH + 30)
            else:
                n_desc = p[0]
                sys_s.mem.w32(ADDR_SPR_2D_BASE, p[2] & 0xFFFFFFFF)
                sys_s.mem.w32(ADDR_SPR_2D_Z, p[3] & 0xFFFFFFFF)
                fn = ADDR_SPR_DRAW_2D if pk == 3 else ADDR_SPR_DRAW_LIST
                sys_s.call(fn, r5=ADDR_SPR_DATA + n_desc * 16, r13=ADDR_SPR_DATA, max_steps=200000)
                s_f30 = 0

            s_cnt, s_ln, s_left, s_cmds = sh2_read_list0(sys_s)
            s_par = sys_s.mem.r16(ADDR_GBR + 68)
            if (s_cnt, s_ln, s_left, s_f30, s_par, s_cmds) != (c_cnt, c_ln, c_left, c_f30, c_par, c_cmds):
                diff = f"hdr sh2=({s_cnt},{s_ln},{s_left},0x{s_f30:04X},{s_par}) c=({c_cnt},{c_ln},{c_left},0x{c_f30:04X},{c_par})"
                for k in range(min(len(s_cmds), len(c_cmds))):
                    if s_cmds[k] != c_cmds[k]:
                        diff += f"\n  cmd[{k}] sh2={[hex(w) for w in s_cmds[k]]}\n  cmd[{k}] c  ={[hex(w) for w in c_cmds[k]]}"
                        break
                raise AssertionError(f"sprite path={pk} case {idx}: {diff}")
            counts[pk] += 1
    return counts


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("-n", "--transforms", type=int, default=3,
                    help="Random transforms per model (default: 3)")
    ap.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 4,
                    help="Parallel worker processes")
    args = ap.parse_args()

    t_start = time.time()
    with tempfile.TemporaryDirectory() as tmpdir:
        exe = compile_harness(tmpdir)

        # 1. Matrix stack & lighting
        mp, mt = test_mtx_and_lighting(exe, tmpdir)
        print(f"mtx + lighting: {mp}/{mt} exact")

        # 2. All 5 sprite paths
        sc = test_sprites(exe, tmpdir)
        names = ["spr_draw_obj", "spr_draw_billboard", "spr_draw_billboard_unscaled",
                 "spr_draw_2d", "spr_draw_list"]
        print("sprites: " + ", ".join(f"{names[k]}={sc[k]}/{sc[k]}" for k in range(5)) + " exact")

        # 3. All 17 model groups in parallel
        work = [
            (name, path, base, exe, tmpdir, args.transforms)
            for name, path, base in MODEL_GROUPS
        ]
        tot_models = 0
        tot_pass = 0
        tot_cases = 0
        tot_cmds = 0
        with ProcessPoolExecutor(max_workers=args.jobs) as ex:
            for name, nm, p, n, nc, dt in ex.map(run_model_group_worker, work):
                print(f"  {name:8s}: {nm:3d} models, {p:4d}/{n:4d} cases exact ({nc:6d} cmds, {dt:.1f}s)")
                tot_models += nm
                tot_pass += p
                tot_cases += n
                tot_cmds += nc

    elapsed = time.time() - t_start
    print(f"TOTAL: {tot_models} models, {tot_pass}/{tot_cases} model cases + {mp} mtx + {sum(sc.values())} sprite = {tot_pass + mp + sum(sc.values())} exact ({tot_cmds} cmds) in {elapsed:.1f}s")


if __name__ == "__main__":
    main()
