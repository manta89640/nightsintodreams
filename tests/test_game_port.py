#!/usr/bin/env python3
"""Checks port/common/{obj,game,anim,player,camera,ground,stage}.c against
the game's own SH-2 code, run in tools/sh2sys on 0NIGHTS and the extracted
stage data:
  1. the object system
  2. DEMO input (func_0602FD70), DEMO00..DEMO10
  3. the animation step (func_06029B94) on PLMOT.BIN
  4. path_eval and path_place_obj on all 6 normal stages
  5. math_atan2, math_angle_step_toward, flight velocity (func_06024612) and
     the chase camera (func_06030344) on made-up inputs
  6. floor, ceiling and surface type under random points (func_0601030C,
     func_06010BA0) on all 6 normal stages
  7. the 6 normal-stage DEMOs (DEMO00, 02, ..., 10): tools/sh2sys boots the
     game, loads the stage as the attract mode does and plays the demo with
     the game's own frame (game_mode_play, every object); the port sets the
     stage up its own way (stage_demo_init) and runs its game_frame. The
     player object, its work blocks (r12, r13), the camera object, GBR's
     camera block and the two objects' places in the lists must match from the
     start state on. The port does not have most of the stage's objects, so
     each demo is only exact up to the first tick where one of them changes
     the player or camera in a way not ported; EXACT_TICKS records how far
     that is, and the test fails if a demo gets less far.
"""
import argparse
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

# Addresses in 0NIGHTS
ADDR_GBR = 0x060FFC00
ADDR_MATH_ATAN2 = 0x06007C1C
ADDR_MTX_INIT = 0x0600C9C8
ADDR_OBJ_INIT = 0x0600D088
ADDR_OBJ_ALLOC = 0x0600D0D0
ADDR_OBJ_FREE = 0x0600D1A0
ADDR_OBJ_RUN_LIST = 0x0600D1F8
ADDR_OBJ_FREE_LIST = 0x0600D230
ADDR_OBJ_FREE_LEVEL = 0x0600D24A
ADDR_OBJ_FREE_LOAD = 0x0600D290
ADDR_OBJ_MOVE_LIST = 0x0600D2A8
ADDR_OBJ_CHAIN_ALLOC = 0x0600D2E0
ADDR_OBJ_CHAIN_FREE = 0x0600D3A0
ADDR_OBJ_POOL = 0x060D0000
ADDR_OBJ_COUNT = 0x060FFFE4
ADDR_OBJ_LIST_HEADS = 0x060FFFA0
ADDR_OBJ_FREE_HEAD = 0x060FFFE0

ADDR_PATH_PLACE_OBJ = 0x06018E8C
ADDR_PATH_EVAL = 0x06018EB4
ADDR_BRANCH_FLAGS = 0x06018CBC

ADDR_PLAYER_VEL = 0x06024612
ADDR_ANIM_STEP = 0x06029B94
ADDR_ANIM_DIR = 0x06029ED4
ADDR_MORPH_STEP = 0x0602AFD4
ADDR_DEMO_STEP = 0x0602FD70
ADDR_DEMO_BUF = 0x06073000
ADDR_PAD_RAW = 0x060D9050
ADDR_DEMO_MODE = 0x060D9074
ADDR_DEMO_PTR = 0x060D9078

ADDR_CAM_INIT = 0x0602FF50
ADDR_CAM_UPDATE = 0x06030344
ADDR_CAM_HEIGHT_EVAL = 0x06031BA4
ADDR_ASPECT_PATCH = 0x0601EA2C
ADDR_MTX_TOP = 0x060FFE00
ADDR_ANGLE_STEP = 0x06031DFE
ADDR_CAM_LEAD_VX = 0x0602FF30
ADDR_CAM_TRACK_Y = 0x0602FF34
ADDR_CAM_PITCH_DIST = 0x0602FF38
ADDR_PLAYER_OBJ_PTR = 0x060F3064
ADDR_CAM_OBJ_PTR = 0x060F309C
ADDR_ASPECT_MODE = 0x060CB001

ADDR_PRG_OVERLAY = 0x060B0000
ADDR_PLMOT = 0x002A0000

NORMAL_STAGE_PRG = {0: "PRG1P.BIN", 2: "PRG2P.BIN", 4: "PRG3P.BIN", 6: "PRG4P.BIN",
                    8: "PRG5P.BIN", 10: "PRG6P.BIN"}

NORMAL_STAGES = [
    (0,  "Alps",   "PRG1P.BIN", "DEMO00.BIN"),
    (2,  "Snow",   "PRG2P.BIN", "DEMO02.BIN"),
    (4,  "Forest", "PRG3P.BIN", "DEMO04.BIN"),
    (6,  "Ocean",  "PRG4P.BIN", "DEMO06.BIN"),
    (8,  "Rubber", "PRG5P.BIN", "DEMO08.BIN"),
    (10, "Magnet", "PRG6P.BIN", "DEMO10.BIN"),
]


def _s16(v):
    v &= 0xFFFF
    return v - 0x10000 if v & 0x8000 else v


def _s32(v):
    v &= 0xFFFFFFFF
    return v - 0x100000000 if v & 0x80000000 else v


def _s8(v):
    v &= 0xFF
    return v - 0x100 if v & 0x80 else v


HARNESS_C = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "obj.h"
#include "game.h"
#include "anim.h"
#include "player.h"
#include "camera.h"
#include "mtx.h"
#include "stage.h"
#include "be.h"

const uint8_t *land_patch(const struct land *l, unsigned g, unsigned row, unsigned col)
{
    (void)l; (void)g; (void)row; (void)col;
    return NULL;
}
#include "terrain.h"

static uint8_t *slurp(const char *path, uint32_t *out_sz)
{
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        fprintf(stderr, "read failed %s\n", path);
        exit(2);
    }
    fclose(f);
    *out_sz = (uint32_t)sz;
    return buf;
}

/* ---- Test 1: obj_* ---- */
static uint32_t run_log[512];
static uint32_t run_log_n = 0;

static void obj_cb_record(struct obj_sys *os, struct obj_node *o, void *user)
{
    (void)os;
    (void)user;
    run_log[run_log_n++] = (uint32_t)o->b.work0[3];
}

static void obj_cb_self_free(struct obj_sys *os, struct obj_node *o, void *user)
{
    (void)user;
    run_log[run_log_n++] = (uint32_t)o->b.work0[3] | 0x8000u;
    obj_free(os, o);
}

static void cmd_obj(void)
{
    struct obj_sys os;
    obj_init(&os);
    printf("INIT %d\n", os.count);

    struct obj_node *nodes[12];
    int failed = 0;
    for (int i = 0; i < 12; i++) {
        enum obj_list_id lid = (enum obj_list_id)(i % OBJ_LIST_COUNT);
        nodes[i] = obj_alloc(&os, lid, &failed);
        nodes[i]->handler = (i == 3 || i == 7) ? obj_cb_self_free : obj_cb_record;
        nodes[i]->b.work0[3] = (uint8_t)(10 + i);
    }
    obj_move_to_list(&os, nodes[0], OBJ_LIST_EFFECT);
    obj_free(&os, nodes[5]);

    /* Nodes 3 and 7 free themselves. */
    run_log_n = 0;
    for (int l = 0; l < OBJ_LIST_COUNT; l++) {
        obj_run_list(&os, (enum obj_list_id)l, NULL);
    }
    printf("RUN %u", run_log_n);
    for (uint32_t i = 0; i < run_log_n; i++) printf(" %u", run_log[i]);
    printf(" COUNT %d\n", os.count);

    int32_t chain_head = -1;
    uint32_t ch_ok = 0;
    for (int i = 0; i < 5; i++) {
        failed = 0;
        obj_chain_alloc(&os, &chain_head, &failed);
        if (!failed) ch_ok++;
    }
    printf("CHAIN_ALLOC %u %d\n", ch_ok, os.count);
    obj_chain_free(&os, &chain_head);
    printf("CHAIN_FREE %d\n", os.count);

    obj_free_load_lists(&os);
    printf("FREE_LOAD %d\n", os.count);
    obj_free_level_lists(&os);
    printf("FREE_LEVEL %d\n", os.count);

    /* Run the pool dry. */
    obj_init(&os);
    uint32_t ok = 0;
    for (int i = 0; i < 400; i++) {
        failed = 0;
        obj_alloc(&os, (enum obj_list_id)(i & 7), &failed);
        if (!failed) ok++;
    }
    printf("EXHAUST %u %d\n", ok, os.count);
}

/* ---- Test 2: DEMO input replay ---- */
static void cmd_demo(const char *demo_path, int ticks)
{
    uint32_t sz = 0;
    uint8_t *buf = slurp(demo_path, &sz);
    struct game_state gs;
    game_init(&gs);
    game_demo_start(&gs, buf, sz, 0xFFFFu);

    for (int t = 0; t < ticks; t++) {
        game_demo_step(&gs);
        printf("%d %u %u %u %u %u %u %u %u\n",
               t,
               (unsigned)gs.pad1.pad_type,
               (unsigned)gs.pad1.held,
               (unsigned)gs.pad1.trig,
               (unsigned)gs.pad1.analog[0],
               (unsigned)gs.pad1.analog[1],
               (unsigned)gs.pad1.analog[2],
               (unsigned)gs.pad1.analog[3],
               (unsigned)gs.demo.pos);
    }
    free(buf);
}

/* ---- Test 3: Animation ---- */
static void cmd_anim(const char *plmot_path, const char *nights_path)
{
    uint32_t plmot_sz = 0, nights_sz = 0;
    uint8_t *plmot = slurp(plmot_path, &plmot_sz);
    uint8_t *nights = slurp(nights_path, &nights_sz);
    const uint8_t *dir = nights + (0x06029ED4u - 0x06004000u);

    struct anim_state st;
    memset(&st, 0, sizeof(st));
    st.motion_cur = -1;
    int16_t rot_x = 0;
    char line[128];
    while (fgets(line, sizeof(line), stdin)) {
        if (line[0] == 'R') {
            memset(&st, 0, sizeof(st));
            st.motion_cur = -1;
            rot_x = 0;
            continue;
        }
        int req = 0, ticks = 0, roll = 0;
        if (sscanf(line, "M %d %d %d", &req, &ticks, &roll) == 3) {
            st.motion_req = (int16_t)req;
            for (int t = 0; t < ticks; t++) {
                anim_step(&st, dir, plmot, plmot_sz, &rot_x, (int16_t)roll, 0);
                printf("%d %d %u %d %d %d %d",
                       (int)st.motion_cur, (int)st.frame, (unsigned)st.blend_timer,
                       (int)st.pose.axis_format,
                       (int)st.pose.trans[0], (int)st.pose.trans[1], (int)st.pose.trans[2]);
                for (int j = 0; j < ANIM_ANGLE_COUNT; j++) {
                    printf(" %d", (int)st.pose.angles[j]);
                }
                printf("\n");
            }
        }
    }
    free(plmot);
    free(nights);
}

/* ---- Test 4: Course paths ---- */
static void cmd_paths(const char *prg_path, int stage)
{
    uint32_t sz = 0;
    uint8_t *prg = slurp(prg_path, &sz);
    struct path_table pt;
    pt.prg_buf = prg;
    pt.prg_size = sz;
    pt.prg_base = PRG_OVERLAY_BASE;
    pt.course_list_addr = path_stage_course_addr((uint8_t)stage);
    pt.branch_flags = 0;

    char line[128];
    while (fgets(line, sizeof(line), stdin)) {
        int mode = 0, course = 0, cpos = 0, bflags = 0;
        if (sscanf(line, "%d %d %d %d", &mode, &course, &cpos, &bflags) == 4) {
            pt.branch_flags = (uint16_t)bflags;
            if (mode == 0) {
                struct path_sample s;
                path_eval(&pt, (int8_t)course, (int32_t)cpos, &s);
                printf("%d %d %d\n",
                       (int)s.x, (int)s.z, (int)s.yaw);
            } else {
                struct obj_node obj;
                memset(&obj, 0, sizeof(obj));
                obj.b.course = (int8_t)course;
                obj.b.course_pos = (int32_t)cpos;
                path_place_obj(&pt, &obj);
                printf("%d %d %d %d %d\n",
                       (int)obj.b.x, (int)obj.b.z, (int)obj.b.rot_y,
                       (int)obj.b.course, (int)obj.b.course_pos);
            }
        }
    }
    free(prg);
}

/* ---- Test 5: Math, Velocity, Camera ---- */
static void cmd_math(void)
{
    char line[256];
    while (fgets(line, sizeof(line), stdin)) {
        if (line[0] == 'A') {
            int x, y;
            sscanf(line + 2, "%d %d", &x, &y);
            printf("%d\n", (int)math_atan2((int32_t)x, (int32_t)y));
        } else if (line[0] == 'S') {
            int cur, tgt, step;
            sscanf(line + 2, "%d %d %d", &cur, &tgt, &step);
            int16_t c = (int16_t)cur;
            int r = math_angle_step_toward(&c, (int16_t)tgt, (int16_t)step);
            printf("%d %d\n", (int)c, r);
        } else if (line[0] == 'V') {
            struct player_flight_state pf;
            struct obj_node obj;
            memset(&pf, 0, sizeof(pf));
            memset(&obj, 0, sizeof(obj));
            int bt, pa, ia, th, in_, gy, pvx, pvy, fl, vx, vy;
            sscanf(line + 2, "%d %d %d %d %d %d %d %d %d %d %d",
                   &bt, &pa, &ia, &th, &in_, &gy, &pvx, &pvy, &fl, &vx, &vy);
            pf.boost_timer = (uint8_t)bt;
            pf.pitch_ang = (int16_t)pa;
            pf.inertia_ang = (int16_t)ia;
            pf.thrust = (int32_t)th;
            pf.inertia = (int32_t)in_;
            pf.grav_y = (int32_t)gy;
            pf.push_vx = (int32_t)pvx;
            pf.push_vy = (int32_t)pvy;
            pf.input_flags = (uint16_t)fl;
            obj.b.vx = (int32_t)vx;
            obj.b.vy = (int32_t)vy;
            obj.b.work0[4] = (uint8_t)(((uint16_t)pa) >> 8);
            obj.b.work0[5] = (uint8_t)(((uint16_t)pa) & 0xFFu);
            obj.b.rot_z = (int16_t)pa;
            player_step_velocity(&pf, &obj);
            printf("%u %d %d %d %d %d %d\n",
                   (unsigned)pf.boost_timer, (int)pf.thrust, (int)pf.inertia,
                   (int)pf.grav_y, (int)obj.b.vx, (int)obj.b.vy, (int)pf.inertia_ang);
        } else if (line[0] == 'D') {
            int x0, z0, x1, z1;
            sscanf(line + 2, "%d %d %d %d", &x0, &z0, &x1, &z1);
            printf("%d\n", (int)math_dist2d((int16_t)x0, (int16_t)z0, (int16_t)x1, (int16_t)z1));
        } else if (line[0] == 'H') {
            int stage, course, cpos;
            sscanf(line + 2, "%d %d %d", &stage, &course, &cpos);
            static uint8_t *nights_buf = NULL;
            static uint32_t nights_sz = 0;
            if (!nights_buf) {
                nights_buf = slurp("extracted/usa/files/0NIGHTS", &nights_sz);
            }
            struct cam_state cs;
            struct obj_node pl;
            struct cam_world cw;
            memset(&pl, 0, sizeof(pl));
            memset(&cw, 0, sizeof(cw));
            cam_init(&cs, (uint8_t)stage, 0);
            cs.y_smooth_flag = 0;
            pl.b.course = (int8_t)course;
            pl.b.course_pos = (int32_t)cpos;
            pl.b.y = 0x05000000;
            cw.stage = (uint8_t)stage;
            cw.nights = nights_buf;
            cw.nights_size = nights_sz;
            printf("%d\n", (int)cam_stage_height(&cs, &pl, &cw));
        } else if (line[0] == 'C') {
            int stage, aspect, px, py, pz, pvx, pvy, pyaw, hy, yofs;
            sscanf(line + 2, "%d %d %d %d %d %d %d %d %d %d",
                   &stage, &aspect, &px, &py, &pz, &pvx, &pvy, &pyaw, &hy, &yofs);
            struct cam_state cs;
            struct obj_node pl;
            struct mtx_stack ms;
            struct terrain_cam tc;
            memset(&pl, 0, sizeof(pl));
            cam_init(&cs, (uint8_t)stage, 0);
            cs.aspect_mode = (uint8_t)aspect;
            cs.y_smooth_flag = 0; /* hy is the game's already-smoothed track_y */
            cs.yaw_offset = (int16_t)yofs;
            pl.b.x = px; pl.b.y = py; pl.b.z = pz;
            pl.b.vx = pvx; pl.b.vy = pvy;
            pl.b.rot_y = (int16_t)pyaw;
            mtx_init(&ms);
            cam_update_chase(&cs, &pl, hy, &ms, &tc);
            const struct mtx34 *m = mtx_top(&ms);
            printf("%d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",
                   cs.x, cs.y, cs.z, (int)cs.pitch, (int)cs.yaw,
                   cs.focus_x, cs.focus_y, cs.focus_z,
                   (int)cs.sin_yaw, (int)cs.cos_yaw,
                   (int)cs.sin_pitch, (int)cs.cos_pitch,
                   m->m[0][0], m->m[0][1], m->m[0][2], m->m[0][3],
                   m->m[1][0], m->m[1][1], m->m[1][2], m->m[1][3],
                   m->m[2][0], m->m[2][1], m->m[2][2], m->m[2][3]);
        }
    }
}

/* ---- Test 6: DEMO replay of the game's frame ---- */
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { put16(p, (uint16_t)(v >> 16)); put16(p + 2, (uint16_t)v); }

static void pack_body(const struct obj_body *b, uint8_t out[80])
{
    memset(out, 0, 80);
    memcpy(out, b->work0, 14);
    out[14] = b->anim_index;
    out[15] = b->anim_timer;
    put16(out + 16, (uint16_t)b->work16);
    put16(out + 18, b->color);
    put16(out + 20, (uint16_t)b->frame);
    put16(out + 22, (uint16_t)b->rot_x);
    put16(out + 24, (uint16_t)b->rot_y);
    put16(out + 26, (uint16_t)b->rot_z);
    put16(out + 28, b->gouraud);
    out[30] = b->draw_flags;
    out[31] = (uint8_t)b->course;
    put32(out + 32, (uint32_t)b->vx);
    put32(out + 36, (uint32_t)b->vy);
    put32(out + 40, (uint32_t)b->vz);
    put32(out + 44, b->gfx);
    put32(out + 48, (uint32_t)b->x);
    put32(out + 52, (uint32_t)b->y);
    put32(out + 56, (uint32_t)b->z);
    put32(out + 60, (uint32_t)b->course_pos);
    put32(out + 64, (uint32_t)b->work64);
    put32(out + 68, (uint32_t)b->work68);
    put32(out + 72, (uint32_t)b->work72);
    put32(out + 76, (uint32_t)b->work76);
}

static void hex(const uint8_t *p, int n)
{
    putchar(' ');
    for (int i = 0; i < n; i++) printf("%02x", p[i]);
}

static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

static void hex_crc(const uint8_t *p, uint32_t n)
{
    uint32_t c = crc32(p, n);
    uint8_t b[4] = { (uint8_t)(c >> 24), (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c };
    hex(b, 4);
}

/* The player's draw this tick, as demo_trace records the game's. */
#define DRAW_CMDS 4096
static struct vdp1_cmd draw_cmds[DRAW_CMDS];
static int32_t draw_next[DRAW_CMDS];
static struct model_render_ctx draw_ctx;
static struct sprite_ctx draw_sctx = { .mctx = &draw_ctx };
static struct vdp1_zsort_list draw_zl;
static uint8_t draw_vram[0x80000];
static struct player_draw_part draw_parts[PLAYER_DRAW_MAX_PARTS];
static void draw_object(struct player_draw_target *t, uint32_t key);
static struct player_draw_target draw_target = {
    .ctx = &draw_ctx, .sctx = &draw_sctx, .zl = &draw_zl, .vram = draw_vram,
    .vram_size = sizeof draw_vram, .parts = draw_parts, .object = draw_object,
};

/* Each object's draw this tick: its key and where its commands start. */
#define MAX_MARKS 512
static struct { uint32_t key, first; } marks[MAX_MARKS];
static unsigned n_marks;

/* The game's cull parity as each object started, per draw tick: the
 * port doesn't have every object that culls, so it is fed the game's. */
struct parity_rec { uint32_t key; uint16_t parity; uint8_t used; };
static struct parity_rec *parity_recs;
static uint32_t *parity_tick_start, *parity_tick_n;
static uint32_t parity_ticks;
static uint32_t cur_tick;

static void load_parity(const char *path, uint32_t ticks)
{
    uint32_t sz = 0;
    uint8_t *b = slurp(path, &sz);
    parity_tick_start = calloc(ticks + 1, 4);
    parity_tick_n = calloc(ticks + 1, 4);
    parity_recs = malloc(sz + 8);
    parity_ticks = ticks;
    uint32_t n = 0;
    for (uint32_t o = 0; o + 8 <= sz;) {
        uint32_t t = be32(b + o), k = be32(b + o + 4);
        o += 8;
        if (t < ticks) {
            parity_tick_start[t] = n;
            parity_tick_n[t] = k;
        }
        for (uint32_t i = 0; i < k; i++, o += 6) {
            parity_recs[n].key = be32(b + o);
            parity_recs[n].parity = be16(b + o + 4);
            parity_recs[n].used = 0;
            n++;
        }
    }
    free(b);
}

static void draw_object(struct player_draw_target *t, uint32_t key)
{
    if (n_marks < MAX_MARKS) {
        marks[n_marks].key = key;
        marks[n_marks].first = t->zl->count;
        n_marks++;
    }
    if (cur_tick < parity_ticks) {
        struct parity_rec *r = parity_recs + parity_tick_start[cur_tick];
        for (uint32_t i = 0; i < parity_tick_n[cur_tick]; i++, r++) {
            if (r->key == key && !r->used) {
                r->used = 1;
                t->ctx->cull_parity = r->parity;
                break;
            }
        }
    }
}

/* The objects' commands as demo_trace records them. */
static void write_objects(FILE *f, uint32_t tick)
{
    uint8_t h[8];
    put32(h, tick);
    put32(h + 4, n_marks);
    fwrite(h, 1, 8, f);
    for (unsigned i = 0; i < n_marks; i++) {
        uint32_t end = i + 1 < n_marks ? marks[i + 1].first : draw_zl.count;
        uint32_t n = end - marks[i].first;
        put32(h, marks[i].key);
        put16(h + 4, 0);
        put16(h + 6, (uint16_t)n);
        fwrite(h, 1, 8, f);
        for (uint32_t k = marks[i].first; k < end; k++) {
            const struct vdp1_cmd *c = &draw_cmds[k];
            uint16_t w[16] = { c->ctrl, 0, c->pmod, c->colr, c->srca, c->size,
                               (uint16_t)c->xa, (uint16_t)c->ya, (uint16_t)c->xb, (uint16_t)c->yb,
                               (uint16_t)c->xc, (uint16_t)c->yc, (uint16_t)c->xd, (uint16_t)c->yd,
                               c->grda, 0 };
            uint8_t cb[36];
            for (int j = 0; j < 16; j++)
                put16(cb + j * 2, w[j]);
            put32(cb + 32, (uint32_t)c->z_bucket << 16 | c->fine_z);
            fwrite(cb, 1, 36, f);
        }
    }
}

static void draw_begin(const struct stage_play *sp)
{
    vdp1_zsort_begin(&draw_zl, draw_cmds, draw_next, DRAW_CMDS, 0x7FFF, 0, 3);
    draw_target.n_parts = 0;
    draw_target.n_gouraud = 0;
    n_marks = 0;
    /* The game's view: GBR_CAM_FOCAL, the overlay's far clip and fog. */
    draw_ctx.focal = 0x100;
    draw_ctx.far_clip = draw_ctx.far_clip_obj = sp->far_clip;
    draw_ctx.fog_near = sp->fog_near;
    draw_ctx.fog_scale = sp->fog_scale;
    draw_ctx.fog_r = sp->fog_r;
    draw_ctx.fog_g = sp->fog_g;
    draw_ctx.fog_b = sp->fog_b;
    draw_ctx.stage = sp->gs.stage;
    draw_ctx.tick_count = sp->gs.tick_count;
    draw_ctx.model_tex_table = sp->tex.model;
    draw_ctx.model_tex_count = sp->tex.n_model;
    draw_ctx.dyn_tex_slots = sp->dyn_tex;
    draw_ctx.dyn_tex_count = 512;
    draw_sctx.tex_table = sp->tex.sprite;
    draw_sctx.tex_count = sp->tex.n_sprite;
}

static void print_state(const struct stage_play *sp, const char *tag)
{
    uint8_t pl[80], r12[64], r13[64], cam[80], gcam[52];
    pack_body(&sp->pl_obj->b, pl);
    player_pack(&sp->pl, r12, r13);
    cam_pack(&sp->cam, cam, gcam);
    printf("%s", tag);
    hex(pl, 80); hex(r12, 64); hex(r13, 64); hex(cam, 80); hex(gcam, 52);
    static uint8_t lights[0x4E0];
    light_pack(&sp->light, lights);
    hex_crc(lights, sizeof lights);
    uint8_t l2[12];
    for (int k = 0; k < 3; k++) {
        uint32_t v = (uint32_t)sp->light2_dir[k];
        l2[k * 4] = (uint8_t)(v >> 24); l2[k * 4 + 1] = (uint8_t)(v >> 16);
        l2[k * 4 + 2] = (uint8_t)(v >> 8); l2[k * 4 + 3] = (uint8_t)v;
    }
    hex(l2, 12);
    static uint8_t tt[212 * 8];
    for (unsigned i = 0; i < 212; i++) {
        const struct tex_entry *e = &sp->tex.model[i];
        uint16_t w[4] = { e->srca, e->size, e->colr, e->pad };
        for (int k = 0; k < 4; k++) {
            tt[i * 8 + k * 2] = (uint8_t)(w[k] >> 8);
            tt[i * 8 + k * 2 + 1] = (uint8_t)w[k];
        }
    }
    hex_crc(tt, sizeof tt);
    hex_crc(sp->morph.ram, sizeof sp->morph.ram);
    /* The draw: each part's model address and matrix, then the Gouraud CRC. */
    printf(" ");
    for (unsigned i = 0; i < draw_target.n_parts; i++) {
        const struct player_draw_part *d = &draw_parts[i];
        printf("%08x", (unsigned)d->model);
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 4; c++)
                printf("%08x", (unsigned)d->m.m[r][c]);
    }
    if (!draw_target.n_parts)
        printf("-");
    static uint8_t gour[0x8000];
    uint32_t gn = 0;
    for (unsigned i = 0; i < draw_target.n_gouraud; i++) {
        uint32_t a = draw_target.gouraud[i].start, b = draw_target.gouraud[i].end;
        if (b > a && gn + (b - a) <= sizeof gour) {
            memcpy(gour + gn, draw_vram + a, b - a);
            gn += b - a;
        }
    }
    hex_crc(gour, gn);
    /* Where the camera and player objects are in the lists. */
    printf(" ");
    for (int l = 0; l < OBJ_LIST_COUNT; l++) {
        int32_t i = sp->gs.objs.lists[l].head_idx;
        int pos = 0;
        while (i >= 0) {
            const struct obj_node *n = &sp->gs.objs.pool[i];
            if (n == sp->pl_obj || n == sp->cam_obj) {
                printf("%d:%d:%d:%08x,", l, pos++, (int)i, (unsigned)n->handler_id);
            }
            i = n->next_idx;
        }
    }
    printf("\n");
}

static void print_textures(const struct stage_play *sp)
{
    static uint8_t tt[896 * 8];
    for (int which = 0; which < 2; which++) {
        const struct tex_entry *tab = which ? sp->tex.sprite : sp->tex.model;
        unsigned max = which ? TEX_SPRITE_MAX : TEX_MODEL_MAX;
        memset(tt, 0, sizeof tt);
        for (unsigned i = 0; i < max && i < (which ? sp->tex.n_sprite : sp->tex.n_model); i++) {
            put16(tt + i * 8, tab[i].srca);
            put16(tt + i * 8 + 2, tab[i].size);
            put16(tt + i * 8 + 4, tab[i].colr);
            put16(tt + i * 8 + 6, tab[i].pad);
        }
        hex_crc(tt, max * 8);
    }
    uint8_t fr[TEX_FRAMES_MAX * 2];
    memset(fr, 0, sizeof fr);
    for (unsigned i = 0; i < sp->tex.n_frames && i < TEX_FRAMES_MAX; i++)
        put16(fr + i * 2, sp->tex.frames[i]);
    hex_crc(fr, sizeof fr);
    /* The colour tables and pixels the loads wrote, and the cursors. */
    static uint8_t loaded[0x80000];
    uint32_t n = sp->tex.clut_ofs - 0x10000u;
    memcpy(loaded, draw_vram + 0x10000, n);
    memcpy(loaded + n, draw_vram + 0x19800, sp->tex.pix_ofs - 0x19800u);
    hex_crc(loaded, n + sp->tex.pix_ofs - 0x19800u);
    uint8_t cur[8];
    put32(cur, sp->tex.pix_ofs);
    put32(cur + 4, sp->tex.clut_ofs);
    hex(cur, 8);
}

static void cmd_stage(char **a)
{
    struct stage_files f;
    memset(&f, 0, sizeof(f));
    f.nights = slurp(a[0], &f.nights_size);
    f.prg = slurp(a[1], &f.prg_size);
    uint8_t *grd_buf = slurp(a[2], &f.grd_size);
    f.grd = grd_buf;
    f.grd_mut = grd_buf;
    f.plmot = slurp(a[3], &f.plmot_size);
    f.demo = slurp(a[4], &f.demo_size);
    f.rd_hdr = slurp(a[5], &f.rd_hdr_size);
    f.pcomh = slurp(a[6], &f.pcomh_size);
    f.pltex = slurp(a[7], &f.pltex_size);
    f.rd_body = slurp(a[8], &f.rd_body_size);
    f.pcom = slurp(a[9], &f.pcom_size);
    f.vdp1_vram = draw_vram;
    int stage = atoi(a[10]), loading = atoi(a[11]), ticks = atoi(a[12]);
    load_parity(a[13], (uint32_t)ticks);
    FILE *odraw = fopen(a[14], "wb");
    static struct stage_play sp;
    stage_demo_init(&sp, &f, (uint8_t)stage, loading);
    printf("X");
    print_textures(&sp);
    printf("\n");
    sp.draw = &draw_target;
    print_state(&sp, "S");
    for (int t = 0; t < ticks; t++) {
        cur_tick = (uint32_t)t;
        draw_begin(&sp);
        int drew = sp.gs.draw_pass;
        stage_demo_tick(&sp);
        print_state(&sp, "T");
        if (drew && odraw)
            write_objects(odraw, (uint32_t)t);
    }
    if (odraw)
        fclose(odraw);
}

/* ---- Stage object spawner (func_060111D0, func_06011538, func_0601158C) ---- */
static void spawn_test_stub(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct spawn_sys *ss = user;
    spawn_check_despawn(ss, sys, obj);
}

static void spawn_test_bind(struct obj_node *obj, uint16_t idx, void *user)
{
    (void)idx;
    (void)user;
    obj->handler = spawn_test_stub;
}

static void cmd_spawn(const char *nights_path, const char *prg_path, int stage)
{
    uint32_t nsz = 0, psz = 0;
    uint8_t *nights = slurp(nights_path, &nsz);
    uint8_t *prg = slurp(prg_path, &psz);
    static struct obj_sys objs;
    static struct spawn_sys ss;
    obj_init(&objs);
    spawn_init(&ss, nights, nsz, prg, psz, (uint8_t)stage, spawn_test_bind, &ss);
    printf("COUNT %u\n", (unsigned)ss.count);
    char line[128];
    while (fgets(line, sizeof(line), stdin)) {
        long px, pz;
        if (sscanf(line, "%ld %ld", &px, &pz) != 2) {
            continue;
        }
        /* Run despawns first (simulating obj_list_stage before obj_list_effect),
         * then spawn_step (obj_list_effect). */
        obj_run_list(&objs, OBJ_LIST_STAGE, &ss);
        spawn_step(&ss, &objs, (int16_t)px, (int16_t)pz);
        int32_t i = objs.lists[OBJ_LIST_STAGE].head_idx;
        int first = 1;
        while (i >= 0) {
            struct obj_node *n = &objs.pool[i];
            if (!first) putchar(' ');
            first = 0;
            printf("%u:%08x:%d:%d:%d:%d:%d:%d:%d:%d",
                   (unsigned)(n->spawn_slot - 1u), (unsigned)n->handler_id,
                   (int)(n->b.x >> 16), (int)(n->b.y >> 16), (int)(n->b.z >> 16),
                   (int)n->b.course, (int)(n->b.course_pos >> 16),
                   (int)n->b.rot_x, (int)n->b.rot_y, (int)n->b.rot_z);
            i = n->next_idx;
        }
        putchar('\n');
    }
    free(nights);
    free(prg);
}

/* ---- Ground heights (func_0601030C, func_06010348) ---- */
static void cmd_ground(const char *grd_path, const char *rd_hdr_path, int stage)
{
    struct ground g;
    memset(&g, 0, sizeof(g));
    uint8_t *grd = slurp(grd_path, &g.grd_size);
    uint8_t *rd_hdr = NULL;
    g.grd = grd;
    if (strcmp(rd_hdr_path, "-") != 0) {
        rd_hdr = slurp(rd_hdr_path, &g.rd_hdr_size);
        g.rd_hdr = rd_hdr;
    }
    g.stage = (uint8_t)stage;
    char line[128];
    while (fgets(line, sizeof(line), stdin)) {
        long x, z, y;
        if (sscanf(line, "%ld %ld %ld", &x, &z, &y) == 3) {
            int32_t c, fl;
            ground_height(&g, (int32_t)x, (int32_t)z, (int32_t)y, &c, &fl);
            printf("%d %d %u\n", (int)c, (int)fl,
                   (unsigned)ground_surface(&g, (int32_t)x, (int32_t)z, (int32_t)y));
        }
    }
    free(grd);
    free(rd_hdr);
}

int main(int argc, char **argv)
{
    if (argc < 2) return 1;
    if (strcmp(argv[1], "obj") == 0) {
        cmd_obj();
    } else if (strcmp(argv[1], "demo") == 0 && argc >= 4) {
        cmd_demo(argv[2], atoi(argv[3]));
    } else if (strcmp(argv[1], "anim") == 0 && argc >= 4) {
        cmd_anim(argv[2], argv[3]);
    } else if (strcmp(argv[1], "paths") == 0 && argc >= 4) {
        cmd_paths(argv[2], atoi(argv[3]));
    } else if (strcmp(argv[1], "math") == 0) {
        cmd_math();
    } else if (strcmp(argv[1], "stage") == 0 && argc >= 17) {
        cmd_stage(argv + 2);
    } else if (strcmp(argv[1], "ground") == 0 && argc >= 5) {
        cmd_ground(argv[2], argv[3], atoi(argv[4]));
    } else if (strcmp(argv[1], "spawn") == 0 && argc >= 5) {
        cmd_spawn(argv[2], argv[3], atoi(argv[4]));
    } else {
        return 1;
    }
    return 0;
}
"""


# The port's game code the harnesses build (test_sfx_port uses it too).
PORT_SOURCES = [os.path.join(PORT_COMMON, n + ".c") for n in (
    "obj", "game", "anim", "player", "camera", "mtx", "model", "sprite", "ground", "terrain",
    "spawn", "stage", "player_draw", "objdraw", "light", "tex", "sfx")]


def build_harness(tmpdir):
    src = os.path.join(tmpdir, "harness.c")
    exe = os.path.join(tmpdir, "harness")
    with open(src, "w") as f:
        f.write(HARNESS_C)
    c_files = [src] + PORT_SOURCES
    cmd = ["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror",
           f"-I{PORT_COMMON}"] + c_files + ["-o", exe]
    subprocess.run(cmd, check=True)
    return exe


class GameSys(SaturnSys):
    def load_bin(self, addr, data):
        buf, off = self._resolve_ram(addr)
        assert buf is not None, f"unmapped load_bin 0x{addr:08X}"
        buf[off:off + len(data)] = data
        if buf is self.hwram:
            self.cache.clear()

    def call(self, entry, **regs):
        for k, v in regs.items():
            idx = int(k[1:])
            self.r[idx] = v & 0xFFFFFFFF
        self.run(entry)
        return self.r[0]


def make_sys(nights_bytes):
    sys_ = GameSys(limit=5_000_000)
    sys_.load_bin(0x06004000, nights_bytes)
    sys_.gbr = ADDR_GBR
    return sys_


# ---------------------------------------------------------------------------
# Test 1: Object system (obj_*)
# ---------------------------------------------------------------------------
def test_obj(exe, nights_bytes):
    out = subprocess.check_output([exe, "obj"], text=True).strip().splitlines()
    s = make_sys(nights_bytes)

    # Two SH-2 handlers in scratch RAM. Both log body byte 3 to LOG_BUF; the
    # second ORs in 0x8000 and then jumps to obj_free on its own node.
    CB_REC = 0x060F8000
    CB_FREE = 0x060F8020
    LOG_CNT = 0x060F9000
    LOG_BUF = 0x060F9004

    rec_code = struct.pack(
        ">HHHHHHHHHHHHII",
        0x8413,  # +00: mov.b @(3,r1),r0
        0x600C,  # +02: extu.b r0,r0
        0xD204,  # +04: mov.l @(+18),r2
        0x6322,  # +06: mov.l @r2,r3
        0xD404,  # +08: mov.l @(+1C),r4
        0x4308,  # +0A: shll2 r3
        0x334C,  # +0C: add r4,r3
        0x2302,  # +0E: mov.l r0,@r3
        0x6322,  # +10: mov.l @r2,r3
        0x7301,  # +12: add #1,r3
        0x000B,  # +14: rts
        0x2232,  # +16: mov.l r3,@r2
        LOG_CNT, # +18
        LOG_BUF, # +1C
    )
    s.load_bin(CB_REC, rec_code)

    free_code = struct.pack(
        ">HHHHHHHHHHHHHHHHIIII",
        0x8413,  # +00: mov.b @(3,r1),r0
        0x600C,  # +02: extu.b r0,r0
        0xD506,  # +04: mov.l @(+20),r5
        0x205B,  # +06: or r5,r0
        0xD206,  # +08: mov.l @(+24),r2
        0x6322,  # +0A: mov.l @r2,r3
        0xD406,  # +0C: mov.l @(+28),r4
        0x4308,  # +0E: shll2 r3
        0x334C,  # +10: add r4,r3
        0x2302,  # +12: mov.l r0,@r3
        0x6322,  # +14: mov.l @r2,r3
        0x7301,  # +16: add #1,r3
        0x2232,  # +18: mov.l r3,@r2
        0xD004,  # +1A: mov.l @(+2C),r0
        0x402B,  # +1C: jmp @r0 (obj_free takes the body in r1)
        0x0009,  # +1E: nop
        0x00008000,    # +20
        LOG_CNT,       # +24
        LOG_BUF,       # +28
        ADDR_OBJ_FREE, # +2C
    )
    s.load_bin(CB_FREE, free_code)

    s.call(ADDR_OBJ_INIT)
    c0 = s.rd(ADDR_OBJ_COUNT, 4)
    assert out[0] == f"INIT {c0}", f"obj_init mismatch: C={out[0]} SH2={c0}"

    nodes = []
    for i in range(12):
        lid = i % 8
        cb = CB_FREE if i in (3, 7) else CB_REC
        s.call(ADDR_OBJ_ALLOC, r2=ADDR_OBJ_LIST_HEADS + 8 * lid)
        ptr = s.r[3] + 16  # body
        s.wr(ptr - 4, 4, cb)  # handler
        s.wr(ptr + 3, 1, 10 + i)
        nodes.append(ptr)

    s.call(ADDR_OBJ_MOVE_LIST, r1=nodes[0], r4=ADDR_OBJ_LIST_HEADS + 8 * 3)
    s.call(ADDR_OBJ_FREE, r1=nodes[5])

    s.wr(LOG_CNT, 4, 0)
    for l in range(8):
        s.call(ADDR_OBJ_RUN_LIST, r2=ADDR_OBJ_LIST_HEADS + 8 * l)
    log_n = s.rd(LOG_CNT, 4)
    log_vals = [s.rd(LOG_BUF + 4 * i, 4) for i in range(log_n)]
    game_run = "RUN " + str(log_n) + "".join(f" {v}" for v in log_vals) + f" COUNT {s.rd(ADDR_OBJ_COUNT, 4)}"
    assert out[1] == game_run, f"obj_run_list mismatch:\n  C  : {out[1]}\n  SH2: {game_run}"

    CHAIN_HEAD = 0x060F9800
    s.wr(CHAIN_HEAD, 4, 0)
    ch_ok = 0
    for _ in range(5):
        s.call(ADDR_OBJ_CHAIN_ALLOC, r1=CHAIN_HEAD)
        if s.t == 0:
            ch_ok += 1
    game_ca = f"CHAIN_ALLOC {ch_ok} {s.rd(ADDR_OBJ_COUNT, 4)}"
    assert out[2] == game_ca, f"obj_chain_alloc mismatch: C={out[2]} SH2={game_ca}"

    s.call(ADDR_OBJ_CHAIN_FREE, r1=CHAIN_HEAD)
    game_cf = f"CHAIN_FREE {s.rd(ADDR_OBJ_COUNT, 4)}"
    assert out[3] == game_cf, f"obj_chain_free mismatch: C={out[3]} SH2={game_cf}"

    s.call(ADDR_OBJ_FREE_LOAD)
    game_fl = f"FREE_LOAD {s.rd(ADDR_OBJ_COUNT, 4)}"
    assert out[4] == game_fl, f"obj_free_load mismatch: C={out[4]} SH2={game_fl}"

    s.call(ADDR_OBJ_FREE_LEVEL)
    game_fv = f"FREE_LEVEL {s.rd(ADDR_OBJ_COUNT, 4)}"
    assert out[5] == game_fv, f"obj_free_level mismatch: C={out[5]} SH2={game_fv}"

    s.call(ADDR_OBJ_INIT)
    ok = 0
    for i in range(400):
        s.call(ADDR_OBJ_ALLOC, r2=ADDR_OBJ_LIST_HEADS + 8 * (i & 7))
        if s.t == 0:
            ok += 1
    game_ex = f"EXHAUST {ok} {s.rd(ADDR_OBJ_COUNT, 4)}"
    assert out[6] == game_ex, f"exhaust mismatch: C={out[6]} SH2={game_ex}"
    return 7


# ---------------------------------------------------------------------------
# Test 2: DEMO input replay (func_0602FD70)
# ---------------------------------------------------------------------------
def test_demo_input(exe, nights_bytes, ticks=600):
    total = 0
    for stage, name, _prg, demo_file in NORMAL_STAGES:
        demo_path = os.path.join(PRS_DIR, demo_file)
        c_lines = subprocess.check_output(
            [exe, "demo", demo_path, str(ticks)], text=True
        ).strip().splitlines()

        s = make_sys(nights_bytes)
        with open(demo_path, "rb") as f:
            s.load_bin(ADDR_DEMO_BUF, f.read())
        s.wr(ADDR_GBR + 20, 1, stage)
        s.wr(ADDR_DEMO_MODE, 2, 1)  # playback mode
        s.wr(ADDR_DEMO_PTR, 4, ADDR_DEMO_BUF)

        for t in range(ticks):
            s.call(ADDR_DEMO_STEP)
            pad_type = s.rd(ADDR_PAD_RAW + 2, 1)
            held = s.rd(ADDR_GBR + 76, 2)
            trig = s.rd(ADDR_GBR + 78, 2)
            sx = s.rd(ADDR_PAD_RAW + 12, 1)
            sy = s.rd(ADDR_PAD_RAW + 13, 1)
            tr = s.rd(ADDR_PAD_RAW + 14, 1)
            tl = s.rd(ADDR_PAD_RAW + 15, 1)
            dofs = s.rd(ADDR_DEMO_PTR, 4) - ADDR_DEMO_BUF
            game_line = f"{t} {pad_type} {held} {trig} {sx} {sy} {tr} {tl} {dofs}"
            assert c_lines[t] == game_line, (
                f"DEMO {demo_file} tick {t} mismatch:\n  C  : {c_lines[t]}\n  SH2: {game_line}"
            )
            total += 1
    return total


# ---------------------------------------------------------------------------
# Test 3: Animation (func_06029B94 / 06029DCE / 06029E08)
# ---------------------------------------------------------------------------
def test_anim(exe, nights_bytes):
    plmot_path = os.path.join(PRS_DIR, "PLMOT.BIN")
    nights_path = os.path.join(FILES_DIR, "0NIGHTS")
    with open(plmot_path, "rb") as f:
        plmot_bytes = f.read()

    # Picked to cover looping, chaining, blending, holding and all 3 keyframe formats.
    cases = [
        (0, 16, 0), (1, 16, 0), (2, 16, 0), (3, 16, 0),
        (9, 30, 0), (10, 20, 0), (11, 20, 0), (12, 20, 0),
        (15, 20, 0), (18, 20, 0), (23, 20, 0), (30, 20, 0),
        (40, 20, 0), (54, 20, 0), (60, 20, 0), (75, 20, 0),
        (90, 20, 0), (110, 20, 0), (150, 20, 0), (200, 20, 0),
    ]
    stdin_lines = []
    for req, ticks, roll in cases:
        stdin_lines.append(f"M {req} {ticks} {roll}\n")
    c_out = subprocess.check_output(
        [exe, "anim", plmot_path, nights_path],
        input="".join(stdin_lines),
        text=True,
    ).strip().splitlines()

    s = make_sys(nights_bytes)
    s.load_bin(ADDR_PLMOT, plmot_bytes)

    OBJ_ADDR = 0x060F4000
    ANIM_ADDR = 0x060F4200
    POSE_ADDR = 0x060F4400
    for a in range(OBJ_ADDR, POSE_ADDR + 0x200, 4):
        s.wr(a, 4, 0)
    s.wr(OBJ_ADDR + 16, 4, POSE_ADDR)
    s.wr(ANIM_ADDR + 24, 2, 0xFFFF)  # cur_motion = -1

    idx = 0
    for req, ticks, roll in cases:
        s.wr(ANIM_ADDR + 22, 2, req & 0xFFFF)
        s.wr(OBJ_ADDR + 26, 2, roll & 0xFFFF)
        for t in range(ticks):
            s.call(ADDR_ANIM_STEP, r1=OBJ_ADDR, r12=ANIM_ADDR)
            cur_m = _s16(s.rd(ANIM_ADDR + 24, 2))
            frame = _s16(s.rd(ANIM_ADDR + 26, 2))
            blend = s.rd(ANIM_ADDR + 11, 1)
            mflag = _s8(s.rd(ADDR_GBR + 59, 1))
            tx = _s32(s.rd(POSE_ADDR + 0, 4))
            ty = _s32(s.rd(POSE_ADDR + 4, 4))
            tz = _s32(s.rd(POSE_ADDR + 8, 4))
            angs = [_s16(s.rd(POSE_ADDR + 12 + 2 * j, 2)) for j in range(45)]
            game_line = f"{cur_m} {frame} {blend} {mflag} {tx} {ty} {tz}" + "".join(f" {a}" for a in angs)
            assert c_out[idx] == game_line, (
                f"anim motion={req} tick={t} mismatch:\n"
                f"  C  : {c_out[idx][:120]}\n"
                f"  SH2: {game_line[:120]}"
            )
            idx += 1
    return idx


# ---------------------------------------------------------------------------
# Test 4: Course paths (path_eval & path_place_obj)
# ---------------------------------------------------------------------------
def test_paths(exe, nights_bytes):
    rng = random.Random(0x4E494748)
    total = 0
    for stage, name, prg_file, _demo in NORMAL_STAGES:
        prg_path = os.path.join(PRS_DIR, prg_file)
        with open(prg_path, "rb") as f:
            prg_bytes = f.read()

        queries = []
        for i in range(50):
            mode = 0 if i < 40 else 1
            course = rng.randint(0, 3)
            cpos = rng.randint(-0x00800000, 0x06000000)
            bflags = rng.choice([0, 1, 2, 0xFFFF])
            queries.append((mode, course, cpos, bflags))

        stdin_str = "".join(f"{m} {c} {p} {b}\n" for m, c, p, b in queries)
        c_lines = subprocess.check_output(
            [exe, "paths", prg_path, str(stage)], input=stdin_str, text=True
        ).strip().splitlines()

        s = make_sys(nights_bytes)
        s.load_bin(ADDR_PRG_OVERLAY, prg_bytes)
        s.wr(ADDR_GBR + 20, 1, stage)
        OBJ_ADDR = 0x060F4000

        for idx, (mode, course, cpos, bflags) in enumerate(queries):
            s.wr(ADDR_BRANCH_FLAGS, 2, bflags & 0xFFFF)
            if mode == 0:
                s.call(ADDR_PATH_EVAL, r0=course & 0xFF, r3=cpos & 0xFFFFFFFF)
                x = _s32(s.r[6])
                z = _s32(s.r[7])
                yaw = _s16(s.r[12])
                game_line = f"{x} {z} {yaw}"
            else:
                for a in range(OBJ_ADDR, OBJ_ADDR + 64, 4):
                    s.wr(a, 4, 0)
                s.wr(OBJ_ADDR + 31, 1, course & 0xFF)
                s.wr(OBJ_ADDR + 60, 4, cpos & 0xFFFFFFFF)
                s.call(ADDR_PATH_PLACE_OBJ, r1=OBJ_ADDR)
                x = _s32(s.rd(OBJ_ADDR + 48, 4))
                z = _s32(s.rd(OBJ_ADDR + 56, 4))
                yaw = _s16(s.rd(OBJ_ADDR + 24, 2))
                oc = _s8(s.rd(OBJ_ADDR + 31, 1))
                op = _s32(s.rd(OBJ_ADDR + 60, 4))
                game_line = f"{x} {z} {yaw} {oc} {op}"
            assert c_lines[idx] == game_line, (
                f"path stage={name} mode={mode} c={course} pos=0x{cpos & 0xFFFFFFFF:X} b={bflags}:\n"
                f"  C  : {c_lines[idx]}\n  SH2: {game_line}"
            )
            total += 1
    return total


# ---------------------------------------------------------------------------
# Test 5: Math, Velocity, Chase Camera
# ---------------------------------------------------------------------------
def test_math_vel_cam(exe, nights_bytes):
    rng = random.Random(0xC0DE5A70)
    queries = []

    # (0, 0) is skipped: it overflows the SH-2 divider.
    atan_cases = [(1, 0), (-1, 0), (0, 1), (0, -1), (1000, 1000), (-1000, 1000), (1000, -1000), (-1000, -1000)]
    for _ in range(192):
        x = rng.randint(-0x4000000, 0x4000000)
        y = rng.randint(-0x4000000, 0x4000000)
        if x == 0 and y == 0:
            x = 1
        atan_cases.append((x, y))
    for x, y in atan_cases:
        queries.append(("A", f"A {x} {y}\n", (x, y)))

    for stage in (0, 2, 4, 6, 8, 10):
        for course in range(5):
            for _ in range(2):
                cpos = rng.randint(0, 0x04000000)
                queries.append(("H", f"H {stage} {course} {cpos}\n", (stage, course, cpos)))

    for _ in range(100):
        x0 = rng.randint(-0x4000, 0x4000)
        z0 = rng.randint(-0x4000, 0x4000)
        x1 = rng.randint(-0x4000, 0x4000)
        z1 = rng.randint(-0x4000, 0x4000)
        queries.append(("D", f"D {x0} {z0} {x1} {z1}\n", (x0, z0, x1, z1)))

    for _ in range(100):
        cur = rng.randint(-32768, 32767)
        tgt = rng.randint(-32768, 32767)
        step = rng.randint(1, 0x4000)
        queries.append(("S", f"S {cur} {tgt} {step}\n", (cur, tgt, step)))

    for _ in range(200):
        bt = rng.choice([0, 1, 5, 20])
        pa = rng.randint(-32768, 32767)
        ia = rng.randint(-32768, 32767)
        th = rng.randint(0, 0x00180000)
        in_ = rng.randint(0, 0x000C0000)
        gy = rng.randint(-0x00020000, 0x00020000)
        pvx = rng.choice([0, rng.randint(-0x00040000, 0x00040000)])
        pvy = rng.choice([0, rng.randint(-0x00040000, 0x00040000)])
        fl = rng.choice([0, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x05])
        vx = rng.randint(-0x00100000, 0x00100000)
        vy = rng.randint(-0x00100000, 0x00100000)
        args = (bt, pa, ia, th, in_, gy, pvx, pvy, fl, vx, vy)
        queries.append(("V", "V " + " ".join(str(a) for a in args) + "\n", args))

    # Chase camera: 15 cases per normal stage. The game runs first so the C
    # side can be given its smoothed track_y.
    cam_cases = []
    for stage, _name, _prg, _demo in NORMAL_STAGES:
        for _ in range(15):
            aspect = rng.choice([0, 1, 2])
            px = rng.randint(-0x08000000, 0x08000000)
            py = rng.randint(0x00100000, 0x04000000)
            pz = rng.randint(-0x08000000, 0x08000000)
            pvx = rng.randint(-0x00100000, 0x00100000)
            pvy = rng.randint(-0x00100000, 0x00100000)
            pyaw = rng.randint(-32768, 32767)
            cam_cases.append((stage, aspect, px, py, pz, pvx, pvy, pyaw))

    s = make_sys(nights_bytes)
    game_cam_lines = []
    for stage, aspect, px, py, pz, pvx, pvy, pyaw in cam_cases:
        PL_ADDR = 0x060F4400
        CAM_ADDR = 0x060F4500
        for a in range(PL_ADDR, CAM_ADDR + 96, 4):
            s.wr(a, 4, 0)
        s.wr(ADDR_GBR + 20, 1, stage)
        s.wr(ADDR_GBR + 30, 1, 0)
        s.wr(ADDR_GBR + 31, 1, 0)
        s.wr(ADDR_GBR + 60, 1, 0)
        s.wr(ADDR_GBR + 63, 1, 0)
        s.wr(ADDR_GBR + 107, 1, 0)
        s.wr(ADDR_ASPECT_MODE, 1, aspect)
        s.wr(0x06030890, 4, (0x00010000, 0x00013000, 0x00011800)[aspect])
        s.wr(ADDR_PLAYER_OBJ_PTR, 4, PL_ADDR)
        s.wr(PL_ADDR + 48, 4, px & 0xFFFFFFFF)
        s.wr(PL_ADDR + 52, 4, py & 0xFFFFFFFF)
        s.wr(PL_ADDR + 56, 4, pz & 0xFFFFFFFF)
        s.wr(PL_ADDR + 32, 4, pvx & 0xFFFFFFFF)
        s.wr(PL_ADDR + 36, 4, pvy & 0xFFFFFFFF)
        s.wr(PL_ADDR + 24, 2, pyaw & 0xFFFF)
        s.call(ADDR_CAM_INIT, r1=CAM_ADDR)
        s.wr(CAM_ADDR + 4, 1, 0)
        s.call(ADDR_MTX_INIT)
        s.call(ADDR_CAM_UPDATE, r1=CAM_ADDR)
        ty = _s32(s.rd(ADDR_CAM_TRACK_Y, 4))
        yofs = _s16(s.rd(CAM_ADDR + 20, 2))
        mtx_ptr = s.rd(ADDR_GBR + 0x78, 4)
        m_vals = [_s32(s.rd(mtx_ptr + 4 * k, 4)) for k in range(12)]
        game_vals = [
            _s32(s.rd(ADDR_GBR + 160, 4)),
            _s32(s.rd(ADDR_GBR + 164, 4)),
            _s32(s.rd(ADDR_GBR + 168, 4)),
            _s16(s.rd(ADDR_GBR + 192, 2)),
            _s16(s.rd(ADDR_GBR + 194, 2)),
            _s32(s.rd(ADDR_GBR + 196, 4)),
            _s32(s.rd(ADDR_GBR + 200, 4)),
            _s32(s.rd(ADDR_GBR + 204, 4)),
            _s16(s.rd(ADDR_GBR + 172, 2)),
            _s16(s.rd(ADDR_GBR + 176, 2)),
            _s16(s.rd(ADDR_GBR + 180, 2)),
            _s16(s.rd(ADDR_GBR + 184, 2)),
        ] + m_vals
        game_cam_lines.append(" ".join(str(v) for v in game_vals))
        args = (stage, aspect, px, py, pz, pvx, pvy, pyaw, ty, yofs)
        queries.append(("C", "C " + " ".join(str(a) for a in args) + "\n", len(game_cam_lines) - 1))

    c_lines = subprocess.check_output(
        [exe, "math"], input="".join(q[1] for q in queries), text=True
    ).strip().splitlines()

    SCRATCH_CUR = 0x060F4000
    OBJ_ADDR = 0x060F4100
    W12_ADDR = 0x060F4200
    W13_ADDR = 0x060F4300

    total = 0
    for idx, (kind, _cmd, args) in enumerate(queries):
        if kind == "A":
            x, y = args
            r = _s16(s.call(ADDR_MATH_ATAN2, r2=x & 0xFFFFFFFF, r3=y & 0xFFFFFFFF))
            assert c_lines[idx] == str(r), f"atan2({x},{y}): C={c_lines[idx]} SH2={r}"
        elif kind == "H":
            st, crs, cpos = args
            for a in range(CAM_ADDR, CAM_ADDR + 80, 4):
                s.wr(a, 4, 0)
            for a in range(PL_ADDR, PL_ADDR + 80, 4):
                s.wr(a, 4, 0)
            s.wr(ADDR_GBR + 20, 1, st)
            s.wr(ADDR_GBR + 63, 1, 0)
            s.wr(ADDR_GBR + 28, 2, 0)
            s.wr(ADDR_GBR + 200, 4, 0x05000000)
            s.wr(0x0602FF48, 4, 0)
            s.wr(0x060F3064, 4, PL_ADDR)
            s.wr(CAM_ADDR + 16, 4, PL_ADDR)
            s.wr(PL_ADDR + 31, 1, crs & 0xFF)
            s.wr(PL_ADDR + 52, 4, 0x05000000)
            s.wr(PL_ADDR + 60, 4, cpos & 0xFFFFFFFF)
            fn = s.rd(0x06031298 + st * 4, 4)
            s.call(fn, r1=CAM_ADDR)
            game_y = _s32(s.r[6])
            assert c_lines[idx] == str(game_y), f"height_curve({args}): C={c_lines[idx]} SH2={game_y}"
        elif kind == "D":
            x0, z0, x1, z1 = args
            r = _s32(s.call(0x06007D4A, r2=x0 & 0xFFFFFFFF, r3=z0 & 0xFFFFFFFF,
                            r4=x1 & 0xFFFFFFFF, r5=z1 & 0xFFFFFFFF))
            assert c_lines[idx] == str(r), f"dist2d({args}): C={c_lines[idx]} SH2={r}"
        elif kind == "S":
            cur, tgt, step = args
            ret = _s32(s.call(ADDR_ANGLE_STEP, r8=cur & 0xFFFF, r9=tgt & 0xFFFF, r10=step & 0xFFFF))
            new_cur = _s16(s.r[8])
            game_line = f"{new_cur} {ret}"
            assert c_lines[idx] == game_line, f"angle_step({args}): C={c_lines[idx]} SH2={game_line}"
        elif kind == "V":
            bt, pa, ia, th, in_, gy, pvx, pvy, fl, vx, vy = args
            for a in range(OBJ_ADDR, W13_ADDR + 64, 4):
                s.wr(a, 4, 0)
            s.wr(OBJ_ADDR + 4, 2, pa & 0xFFFF)
            s.wr(OBJ_ADDR + 32, 4, vx & 0xFFFFFFFF)
            s.wr(OBJ_ADDR + 36, 4, vy & 0xFFFFFFFF)
            s.wr(W12_ADDR + 14, 2, fl & 0xFFFF)
            s.wr(W13_ADDR + 0, 1, bt & 0xFF)
            s.wr(W13_ADDR + 8, 2, pa & 0xFFFF)
            s.wr(W13_ADDR + 10, 2, ia & 0xFFFF)
            s.wr(W13_ADDR + 36, 4, gy & 0xFFFFFFFF)
            s.wr(W13_ADDR + 40, 4, th & 0xFFFFFFFF)
            s.wr(W13_ADDR + 44, 4, in_ & 0xFFFFFFFF)
            s.wr(ADDR_GBR + 576, 4, pvx & 0xFFFFFFFF)
            s.wr(ADDR_GBR + 580, 4, pvy & 0xFFFFFFFF)
            s.call(ADDR_PLAYER_VEL, r1=OBJ_ADDR, r12=W12_ADDR, r13=W13_ADDR)
            game_line = (
                f"{s.rd(W13_ADDR + 0, 1)} "
                f"{_s32(s.rd(W13_ADDR + 40, 4))} "
                f"{_s32(s.rd(W13_ADDR + 44, 4))} "
                f"{_s32(s.rd(W13_ADDR + 36, 4))} "
                f"{_s32(s.rd(OBJ_ADDR + 32, 4))} "
                f"{_s32(s.rd(OBJ_ADDR + 36, 4))} "
                f"{_s16(s.rd(W13_ADDR + 10, 2))}"
            )
            assert c_lines[idx] == game_line, (
                f"player_step_velocity({args}):\n  C  : {c_lines[idx]}\n  SH2: {game_line}"
            )
        elif kind == "C":
            game_line = game_cam_lines[args]
            assert c_lines[idx] == game_line, (
                f"cam_update_chase case {args} ({cam_cases[args]}) mismatch:\n"
                f"  C  : {c_lines[idx]}\n  SH2: {game_line}"
            )
        total += 1
    return total


# ---------------------------------------------------------------------------
# Ground heights and surface (func_0601030C, func_06010BA0)
# ---------------------------------------------------------------------------
def _ground_points(stage):
    """The stage loaded by the game, and its points: random ones over the
    map and just off it, and the corners of quads."""
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    from sh2sys.stage import StageSys, GBR
    s = StageSys(stage)
    for buf in (0, 0x200):
        s.wr(0x060FBBFC + buf, 1, 0)   # no solid objects registered
    obj = 0x060F4000
    h_fn = s.rd(GBR + 544, 4)
    s_fn = s.rd(GBR + 548, 4)
    rng = random.Random(0x6E64 + stage)
    pts = []
    for _ in range(300):
        pts.append((rng.randint(-0x01000000, 0x28000000), rng.randint(-0x01000000, 0x28000000), 0))
    for _ in range(100):
        pts.append((rng.randint(0, 0x1F) << 24 | rng.randint(0, 7) << 21,
                    rng.randint(0, 0x1F) << 24 | rng.randint(0, 7) << 21, 0))
    if stage == 2:
        # Exercise Snow's overhangs (ice arch, bridge strips, cave strips) above & below
        for _ in range(100):
            pts.append((rng.randint(0x11630000, 0x16FD0000),
                        rng.randint(0x06830000, 0x117D0000),
                        rng.randint(0x04000000, 0x10000000)))
        for _ in range(100):
            pts.append((rng.randint(0x02400000, 0x0BBF0000),
                        rng.randint(0x01DF0000, 0x10FF0000),
                        rng.randint(0x04000000, 0x12000000)))
    out = []
    for x, z, y in pts:
        s.wr(obj + 52, 4, y & 0xFFFFFFFF)
        s.r[1] = obj
        s.r[2] = x & 0xFFFFFFFF
        s.r[3] = z & 0xFFFFFFFF
        s.run(h_fn)
        ceil, floor = _s32(s.r[4]), _s32(s.r[5])
        s.r[1] = obj
        s.r[2] = x & 0xFFFFFFFF
        s.r[3] = z & 0xFFFFFFFF
        s.run(s_fn)
        out.append(f"{ceil} {floor} {s.r[4] & 0xFFFFFFFF}")
    return pts, out


def test_spawn(exe, nights_bytes):
    """Differential check of spawn_init / spawn_step (func_060111D0, 06011538,
    0601158C) against the original SH-2 code across all 6 normal stages."""
    rng = random.Random(0x5A0A5A0A)
    total_steps = 0
    total_objs = 0
    for stage, name, prg_file, _demo in NORMAL_STAGES:
        prg_path = os.path.join(PRS_DIR, prg_file)
        with open(prg_path, "rb") as f:
            prg_bytes = f.read()
        s = make_sys(nights_bytes)
        s.load_bin(ADDR_PRG_OVERLAY, prg_bytes)
        s.call(ADDR_OBJ_INIT)
        s.wr(ADDR_GBR + 20, 1, stage)
        s.wr(ADDR_GBR + 30, 1, 0)  # 1P mode
        s.call(0x060111D0)
        sh2_count = s.rd(ADDR_GBR + 912, 4)

        # Build a 25-step walk covering the stage's start area and moving forward/back.
        px, pz = 0x1100, 0x0B00
        steps = []
        for k in range(25):
            steps.append((px, pz))
            px = max(0x0100, min(0x2200, px + rng.randint(-0x180, 0x180)))
            pz = max(0x0100, min(0x1800, pz + rng.randint(-0x180, 0x180)))

        c_lines = subprocess.check_output(
            [exe, "spawn", os.path.join(FILES_DIR, "0NIGHTS"), prg_path, str(stage)],
            input="".join(f"{x} {z}\n" for x, z in steps),
            text=True,
        ).splitlines()
        assert c_lines[0] == f"COUNT {sh2_count}", f"spawn count {name}: C={c_lines[0]} SH2={sh2_count}"

        PL_ADDR = 0x060F4000
        SPAWNER_OBJ = 0x060F4100
        s.wr(0x060F3064, 4, PL_ADDR)  # player_obj
        # Allocate a dummy node for func_06011538/158C; player_trail is at 0x060DE000?
        # Read player_trail and player_trail_head addresses directly from func_060115C0's pool!
        trail_addr = s.rd(0x06011600, 4)
        trail_head_addr = s.rd(0x06011604, 4)
        s.wr(trail_head_addr, 2, 16)  # (head - 16) & 0xFF0 == 0
        s.wr(trail_addr + 0, 2, steps[0][0] & 0xFFFF)
        s.wr(trail_addr + 8, 2, steps[0][1] & 0xFFFF)

        OBJ_LIST_STAGE = 0x060FFFB0
        SLOTS_BASE = 0x060FD7FC
        for k, (x, z) in enumerate(steps):
            # Simulate despawn on obj_list_stage (0x06011A08) before spawner runs
            node = s.rd(OBJ_LIST_STAGE, 4)
            while node and not (node & 0x80000000):
                nxt = s.rd(node, 4)
                slot = s.rd(node + 8, 4)
                if slot and _s8(s.rd(slot + 1, 1)) < 0:
                    s.wr(slot + 1, 1, 1)
                    s.call(ADDR_OBJ_FREE, r1=node + 16)
                node = nxt

            s.wr(PL_ADDR + 48, 4, (x << 16) & 0xFFFFFFFF)
            s.wr(PL_ADDR + 56, 4, (z << 16) & 0xFFFFFFFF)
            if k == 0:
                s.call(0x06011538, r1=SPAWNER_OBJ + 16)
            else:
                s.call(0x0601158C, r1=SPAWNER_OBJ + 16)
            s.wr(trail_addr + 0, 2, x & 0xFFFF)
            s.wr(trail_addr + 8, 2, z & 0xFFFF)

            # Collect obj_list_stage from SH-2
            sh2_items = []
            node = s.rd(OBJ_LIST_STAGE, 4)
            while node and not (node & 0x80000000):
                slot = s.rd(node + 8, 4)
                ridx = (slot - SLOTS_BASE) // 4
                hid = s.rd(node + 12, 4)
                b = node + 16
                ox = _s16(s.rd(b + 48, 2))
                oy = _s16(s.rd(b + 52, 2))
                oz = _s16(s.rd(b + 56, 2))
                crs = _s8(s.rd(b + 31, 1))
                cpos = _s16(s.rd(b + 60, 2))
                rx = _s16(s.rd(b + 22, 2))
                ry = _s16(s.rd(b + 24, 2))
                rz = _s16(s.rd(b + 26, 2))
                sh2_items.append(f"{ridx}:{hid:08x}:{ox}:{oy}:{oz}:{crs}:{cpos}:{rx}:{ry}:{rz}")
                node = s.rd(node, 4)
            sh2_line = " ".join(sh2_items)
            assert c_lines[k + 1] == sh2_line, (
                f"spawn {name} step {k} ({x:#x},{z:#x}):\n  C  : {c_lines[k+1][:200]}\n  SH2: {sh2_line[:200]}"
            )
            total_steps += 1
            total_objs += len(sh2_items)
    return total_steps, total_objs


def test_ground(exe):
    total = 0
    for stage, name, _prg, _demo in NORMAL_STAGES:
        pts, game = _ground_points(stage)
        grd = os.path.join(PRS_DIR, "GRD%s.BIN" % GRD_STEMS[stage])
        rd_hdr = os.path.join(PRS_DIR, "RD2PH.BIN") if stage == 2 else "-"
        c_out = subprocess.check_output(
            [exe, "ground", grd, rd_hdr, str(stage)],
            input="".join(f"{x} {z} {y}\n" for x, z, y in pts), text=True).splitlines()
        for (x, z, y), g, c in zip(pts, game, c_out):
            assert g == c, f"ground {name} ({x:#x}, {z:#x}, {y:#x}): game {g}, C {c}"
            total += 1
    return total


# ---------------------------------------------------------------------------
# Test 6: DEMO replay of the game's frame (DEMO00, 02, 04, 06, 08, 10)
# ---------------------------------------------------------------------------
# Byte ranges not compared: the work-block and pose pointers in the player
# body, and the target pointer in the camera body (game addresses).
POINTERS = {"pl": (8, 20), "r12": (32, 36), "cam": (16, 20)}
FIELDS = ("pl", "r12", "r13", "cam", "gcam", "lights", "light2", "textab", "morph", "draw", "gouraud")
STATE_FIELDS = ("pl", "r12", "r13", "cam", "gcam")
DRAW_FIELDS = ("lights", "light2", "textab", "morph", "draw", "gouraud")
GRD_STEMS = {0: "ALPS", 2: "SNOW", 4: "FORES", 6: "OCEAN", 8: "RUBBE", 10: "MAGNE"}


def _game_lists(snap):
    """The camera's and player's places in the game's object lists, as the C
    harness prints them."""
    out = []
    for lid, items in enumerate(snap["lists"]):
        pos = 0
        for idx, handler in items:
            if idx in (snap["pl_idx"], snap["cam_idx"]):
                out.append("%d:%d:%d:%08x," % (lid, pos, idx, handler))
                pos += 1
    return "".join(out)


def _masked(name, data):
    if name in POINTERS:
        a, b = POINTERS[name]
        data = data[:a] + bytes(b - a) + data[b:]
    return data


def _first_diff(game, c_parts, fields):
    """The first differing field of `fields` as (name, offset, game bytes,
    C bytes), or None. The lists are checked with the state fields."""
    for k, name in enumerate(FIELDS):
        if name not in fields or name not in game:
            continue
        g = _masked(name, game[name])
        c = _masked(name, bytes.fromhex(c_parts[k].replace("-", "")))
        if g != c:
            off = next((i for i in range(min(len(g), len(c))) if g[i] != c[i]), min(len(g), len(c)))
            off &= ~1
            return name, off, g[off:off + 4].hex() or "end", c[off:off + 4].hex() or "end"
    if fields is STATE_FIELDS and _game_lists(game) != c_parts[len(FIELDS)]:
        return "lists", 0, _game_lists(game), c_parts[len(FIELDS)]
    return None


# What spawn_record (func_060114A8, D_060118B4) makes of each placement kind:
# the handler a fixed kind gets, else the type record names it (kinds 3, 4
# and 6).
_KIND_HANDLER = {0: 0x0603CF3C, 1: 0x0603D108, 2: 0x0603D170, 5: 0x0603D000, 7: 0x0603CF50,
                 8: 0x060C23B8, 9: 0x060C1398}


def slot_types(stage):
    """The first handler of each placed object of a stage (D_06011A24, D_06011AA4)."""
    with open(os.path.join(FILES_DIR, "0NIGHTS"), "rb") as f:
        nights = f.read()
    with open(os.path.join(PRS_DIR, NORMAL_STAGE_PRG[stage]), "rb") as f:
        prg = f.read()

    def rd(addr, n):
        data, base = (prg, ADDR_PRG_OVERLAY) if addr >= ADDR_PRG_OVERLAY else (nights, 0x06004000)
        return int.from_bytes(data[addr - base:addr - base + n], "big")
    types, place = rd(0x06011A24 + 4 * stage, 4), rd(0x06011AA4 + 4 * stage, 4)
    out = []
    while not rd(place, 2) & 0x8000:
        t = types + rd(place, 1) * 16
        kind = rd(t + 14, 2)
        out.append(_KIND_HANDLER.get(kind, rd(t + 8, 4) if kind == 6 else rd(t, 4)))
        place += 16
    return out


def _masked_cmds(cmds):
    """Commands without the words VDP1 doesn't read, which the game leaves
    as the list buffer had them: a polygon's CMDSRCA and CMDSIZE, a normal
    sprite's corners B-D, a scaled sprite's B and D (or, scaled about a zoom
    point, where B is its size, C and D), and CMDGRDA without Gouraud
    shading."""
    out = bytearray(cmds)
    for c in range(0, len(out), 36):
        kind = out[c + 1] & 15
        if kind >= 4:
            out[c + 8:c + 12] = bytes(4)
        elif kind == 0:
            out[c + 16:c + 28] = bytes(12)
        elif kind == 1 and out[c] & 15:
            out[c + 20:c + 28] = bytes(8)
        elif kind == 1:
            out[c + 16:c + 20] = out[c + 24:c + 28] = bytes(4)
        if not out[c + 5] & 4:
            out[c + 28:c + 30] = bytes(2)
    return bytes(out)


def _objects(data):
    """(key, commands) of each object in a tick's draw record."""
    out, i = [], 0
    while i < len(data):
        key, n = int.from_bytes(data[i:i + 4], "big"), int.from_bytes(data[i + 6:i + 8], "big")
        out.append((key, _masked_cmds(data[i + 8:i + 8 + 36 * n])))
        i += 8 + 36 * n
    return out


def _by_key(objs):
    out = {}
    for key, cmds in objs:
        out.setdefault(key, []).append(cmds)
    return out


def _odraw_stats(game_objs, port_objs, types):
    """For each kind of object (the first handler of a placed object, else
    the handler obj_run_list called): [the game's commands, its draws (an
    object on a draw tick, with commands), those the port has too, the
    commands of those the port draws the same, the first draw that isn't
    (tick, key)]."""
    stats = {}
    for t, objs in game_objs.items():
        port = _by_key(port_objs.get(t, []))
        for key, draws in _by_key(objs).items():
            kind = types[key] if key < len(types) else key
            for k, cmds in enumerate(draws):
                if not cmds:
                    continue
                s = stats.setdefault(kind, [0, 0, 0, 0, None])
                s[0] += len(cmds) // 36
                s[1] += 1
                mine = port.get(key, [])
                if k < len(mine) and mine[k]:
                    s[2] += 1
                    if mine[k] == cmds:
                        s[3] += len(cmds) // 36
                        continue
                if s[4] is None:
                    s[4] = (t, key)
    return stats


def _show_cmd(c):
    f = struct.unpack(">HHHHHH8hHHi", c)
    return "ctrl %04X pmod %04X colr %04X srca %04X size %04X  (%d,%d) (%d,%d) (%d,%d) (%d,%d) grda %04X z %d" % (
        f[0], f[2], f[3], f[4], f[5], *f[6:14], f[14], f[16])


def replay_one(exe, stage, ticks, show=None):
    """Runs the demo in the game (tools/sh2sys, cached) and in the port from
    the same start. Returns (ticks matched, ticks compared, first divergence
    or None, then the same two for the player's draw: the light manager, the
    morph buffers, the parts drawn and their Gouraud colours; then
    _odraw_stats of every object's VDP1 commands, and how the stage's textures
    differ, or None); the start state counts as tick -1. show=(tick, key)
    prints that object's commands on that tick, the game's beside the C's."""
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import zlib
    from sh2sys import demo_trace
    start, recs = demo_trace.record(stage, ticks)
    files = [os.path.join(FILES_DIR, "0NIGHTS"),
             os.path.join(PRS_DIR, NORMAL_STAGE_PRG[stage]),
             os.path.join(PRS_DIR, "GRD%s.BIN" % GRD_STEMS[stage]),
             os.path.join(PRS_DIR, "PLMOT.BIN"),
             os.path.join(PRS_DIR, demo_trace.DEMO_FILES[stage] + ".BIN"),
             os.path.join(PRS_DIR, "RD%dPH.BIN" % (stage // 2 + 1)),
             os.path.join(PRS_DIR, "PCOMH.BIN"),
             os.path.join(PRS_DIR, "PLTEX.BIN"),
             os.path.join(PRS_DIR, "RD%dP.BIN" % (stage // 2 + 1)),
             os.path.join(PRS_DIR, "PCOM.BIN")]
    game_objs = {t: _objects(zlib.decompress(r["odraw"])) for t, r in enumerate(recs) if "odraw" in r}
    with tempfile.TemporaryDirectory() as tmp:
        parity = os.path.join(tmp, "parity.bin")
        odraw = os.path.join(tmp, "odraw.bin")
        with open(parity, "wb") as f:
            for t, r in enumerate(recs):
                if "odraw" not in r:
                    continue
                data = zlib.decompress(r["odraw"])
                ents, i = [], 0
                while i < len(data):
                    ents.append(data[i:i + 6])
                    i += 8 + 36 * int.from_bytes(data[i + 6:i + 8], "big")
                f.write(struct.pack(">II", t, len(ents)) + b"".join(ents))
        out = subprocess.check_output(
            [exe, "stage"] + files + [str(stage), str(start["loading_frames"]), str(len(recs)),
                                     parity, odraw],
            text=True).splitlines()
        with open(odraw, "rb") as f:
            port_data = f.read()
    tex = out[0].split()
    want = [start["textures"][k].hex() for k in ("model", "sprite", "frames", "vram")]
    tex = tex[:4] + [tex[4] + tex[5]]
    tex_diff = None if tex[1:] == want else "game %s, C %s" % (want, tex[1:])
    out = out[1:]
    result = []
    for fields in (STATE_FIELDS, DRAW_FIELDS):
        matched, div = 0, None
        for t, (game, line) in enumerate(zip([start] + recs, out)):
            diff = _first_diff(game, line.split()[1:], fields)
            if diff:
                div = (t - 1,) + diff
                break
            if t > 0:
                matched += 1
        result.append((matched, div))
    (matched, div), (d_matched, d_div) = result

    port_objs, i = {}, 0
    while i < len(port_data):
        t, n = struct.unpack_from(">II", port_data, i)
        i += 8
        objs = []
        for _ in range(n):
            key, _par, nc = struct.unpack_from(">IHH", port_data, i)
            objs.append((key, _masked_cmds(port_data[i + 8:i + 8 + 36 * nc])))
            i += 8 + 36 * nc
        port_objs[t] = objs
    ostats = _odraw_stats(game_objs, port_objs, slot_types(stage))
    if show:
        t, key = show
        game, port = _by_key(game_objs.get(t, [])).get(key, []), _by_key(port_objs.get(t, [])).get(key, [])
        for k in range(max(len(game), len(port))):
            g, c = game[k] if k < len(game) else b"", port[k] if k < len(port) else b""
            print("draw %d: game %d commands, C %d" % (k, len(g) // 36, len(c) // 36))
            for i in range(0, max(len(g), len(c)), 36):
                if g[i:i + 36]:
                    print("  game", _show_cmd(g[i:i + 36]))
                if c[i:i + 36] and c[i:i + 36] != g[i:i + 36]:
                    print("  C   ", _show_cmd(c[i:i + 36]))
    return matched, len(recs), div, d_matched, d_div, ostats, tex_diff


# Ticks each demo is exact for, and why the next isn't:
#  - DEMO00 (Alps): exact to the end.
#  - DEMO02 (Snow): exact to the end.
#  - DEMO04 (Forest) tick 3487: the state compared here stays exact to the end,
#    but from tick 3448 a Forest enemy (PRG3P 0x060BBDDC, not ported) on
#    NiGHTS' trail moves where a paraloop may start (func_06018B1E), so the
#    port forms a paraloop at 3487 that the game doesn't (test_sfx_port runs
#    to this floor).
#  - DEMO06 (Ocean): exact to the end.
#  - DEMO08 (Rubber): exact to the end.
#  - DEMO10 (Magnet): exact to the end.
EXACT_TICKS = {0: 3600, 2: 3600, 4: 3487, 6: 3600, 8: 3600, 10: 3600}

# Ticks the player's draw (lights, texture table, morph buffers, parts drawn,
# Gouraud colours) is exact for: every demo now matches at least as far as its
# state does, all to the end.
EXACT_DRAW_TICKS = {0: 3600, 2: 3600, 4: 3600, 6: 3600, 8: 3600, 10: 3600}

# The objects' draws: of the VDP1 commands the game's objects put in its lists
# over a demo (models and sprites; the terrain isn't an object's), how many are
# in draws the port makes exactly: the same commands from the same object on
# the same tick, with the game's cull parity fed to each as it starts. The
# floor of each stage; `--survey` lists the kinds of object behind the rest.
EXACT_ODRAW_CMDS = {0: 0, 2: 0, 4: 0, 6: 0, 8: 0, 10: 0}

# The stages whose textures (the tables and what the loads put in VDP1 VRAM)
# are the game's.
TEXTURES_EXACT = set()


def survey(results, rows):
    """The kinds of object by the commands the game draws with them over the
    six demos, and how many of those the port draws exactly. An overlay's
    handlers are its stage's own."""
    kinds = {}
    for stage, r in results:
        for kind, s in r[5].items():
            k = kinds.setdefault(kind if kind < ADDR_PRG_OVERLAY else (kind, stage), [0, 0, {}])
            k[0] += s[0]
            k[1] += s[3]
            k[2][stage] = s
    total = sum(k[0] for k in kinds.values())
    print("  The objects' draws by kind: %d commands, %d%% in exact draws" % (
        total, 100 * sum(k[1] for k in kinds.values()) // max(total, 1)))
    print("    handler          commands  share  so far   exact  stages (the first draw that isn't exact: tick key)")
    upto = 0
    for kind, k in sorted(kinds.items(), key=lambda kv: (-kv[1][0], str(kv[0])))[:rows]:
        upto += k[0]
        name = "%08X" % kind if isinstance(kind, int) else "%08X/%d" % kind
        where = " ".join("%d%s" % (st, "" if s[4] is None else "(%d %X)" % s[4]) for st, s in sorted(k[2].items()))
        print("    %-12s %12d %5.1f%% %6.1f%% %6.1f%%  %s" % (
            name, k[0], 100 * k[0] / total, 100 * upto / total, 100 * k[1] / k[0], where))


def test_demo_replay(exe, ticks, jobs):
    from concurrent.futures import ProcessPoolExecutor
    stages = [st for st, _name, _prg, _demo in NORMAL_STAGES]
    with ProcessPoolExecutor(max_workers=jobs) as pool:
        futs = [pool.submit(replay_one, exe, st, ticks) for st in stages]
        return [(st, f.result()) for st, f in zip(stages, futs)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--replay-ticks", type=int, default=3600,
                    help="60 Hz ticks per DEMO to replay (default 3600, the whole demo)")
    ap.add_argument("--survey", type=int, nargs="?", const=60, metavar="ROWS",
                    help="list the kinds of object by the commands the game draws with them, and how many "
                         "the port draws exactly")
    ap.add_argument("--object", nargs=3, metavar=("STAGE", "TICK", "KEY"),
                    help="print one object's commands on one tick, the game's beside the C's (KEY in hex: "
                         "a placed object's slot, else its handler), and stop")
    ap.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 4)
    args = ap.parse_args()

    t0 = time.monotonic()
    with open(os.path.join(FILES_DIR, "0NIGHTS"), "rb") as f:
        nights_bytes = f.read()

    with tempfile.TemporaryDirectory() as tmpdir:
        exe = build_harness(tmpdir)
        if args.object:
            replay_one(exe, int(args.object[0]), args.replay_ticks, (int(args.object[1]), int(args.object[2], 16)))
            return

        n_obj = test_obj(exe, nights_bytes)
        print(f"  [PASS] obj_*: {n_obj} differential checks exact")

        n_demo = test_demo_input(exe, nights_bytes, ticks=600)
        print(f"  [PASS] game_demo_step (func_0602FD70): {n_demo} ticks across 6 DEMOs exact")

        n_anim = test_anim(exe, nights_bytes)
        print(f"  [PASS] anim_step (func_06029B94): {n_anim} motion ticks (45 joints + root) exact")

        n_path = test_paths(exe, nights_bytes)
        print(f"  [PASS] path_eval & path_place_obj: {n_path} queries across 6 stages exact")

        n_math = test_math_vel_cam(exe, nights_bytes)
        print(f"  [PASS] math/vel/cam (atan2, angle_step, func_06024612, cam): {n_math} checks exact")

        n_ground = test_ground(exe)
        print(f"  [PASS] ground heights and surface (func_0601030C, func_06010BA0): {n_ground} points exact")
        n_sp_steps, n_sp_objs = test_spawn(exe, nights_bytes)
        print(f"  [PASS] stage spawner (func_060111D0, func_06011538/158C): {n_sp_steps} steps ({n_sp_objs} stage objs) exact")

        results = test_demo_replay(exe, args.replay_ticks, args.jobs)
        for stage, (matched, total, div, d_matched, d_div, ostats, tex_diff) in results:
            name = [n for st, n, _p, _d in NORMAL_STAGES if st == stage][0]
            if tex_diff:
                assert stage not in TEXTURES_EXACT, f"DEMO{stage:02d}: the stage's textures differ: {tex_diff}"
                print(f"  [ -- ] DEMO{stage:02d} ({name}) textures differ: {tex_diff}")
            else:
                print(f"  [PASS] DEMO{stage:02d} ({name}) textures (tables, colour tables and pixels in VDP1 VRAM) exact")
            for what, got, floor, dv in (("", matched, EXACT_TICKS, div),
                                         (" draw:", d_matched, EXACT_DRAW_TICKS, d_div)):
                line = f"  DEMO{stage:02d} ({name}){what} start state and {got}/{total} ticks exact"
                if dv:
                    t, field, off, g, c = dv
                    line += f"; first divergence at tick {t}: {field}+{off}: game {g}, C {c}"
                want = min(floor[stage], total)
                assert got >= want, f"DEMO{stage:02d} regressed: {got} < {want} ticks exact\n{line}"
                print("  [PASS]" + line[1:])
            cmds, exact = sum(s[0] for s in ostats.values()), sum(s[3] for s in ostats.values())
            line = (f"  DEMO{stage:02d} ({name}) objects' draw: {exact} of {cmds} commands "
                    f"({100 * exact // max(cmds, 1)}%) in draws that are exact")
            if total >= 3600:
                assert exact >= EXACT_ODRAW_CMDS[stage], \
                    f"DEMO{stage:02d} regressed: {exact} < {EXACT_ODRAW_CMDS[stage]}\n{line}"
            print("  [PASS]" + line[1:])
        if args.survey:
            survey(results, args.survey)

    dt = time.monotonic() - t0
    print(f"ALL GAME PORT TESTS PASSED ({dt:.2f}s)")


if __name__ == "__main__":
    main()
