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

Live flight uses separate regression checks for input, all four mares,
the timer, texture coverage and combat on each stage.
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
#include "pack.h"
#include "panel.h"
#include "enemies.h"
#include "../platform/platform.h"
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
static void cmd_spiral(void)
{
    int x, y, z, yaw, turn;
    while (scanf("%d%d%d%d%d", &x, &y, &z, &yaw, &turn) == 5) {
        struct obj_body loop = { .x = 21 << 16, .y = 37 << 16, .z = 51 << 16,
                                 .rot_y = yaw, .color = turn };
        struct obj_body b = { .x = x, .y = y, .z = z, .rot_x = 256 };
        enemy_spiral_start(&b, &loop);
        for (int tick = 0; tick < 64; ++tick) {
            if (!enemy_spiral_step(&b)) abort();
            printf("%d %d %d %d %d %d\n", b.x, b.y, b.z, b.rot_z, b.rot_x, b.course_pos);
        }
        if (enemy_spiral_step(&b)) abort();
    }
}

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
static struct vdp1_cmd draw_cmds[1024];
static int32_t draw_next[1024];
static struct model_render_ctx draw_ctx;
static struct vdp1_zsort_list draw_zl;
static uint8_t draw_vram[0x80000];
static struct player_draw_part draw_parts[PLAYER_DRAW_MAX_PARTS];
static struct player_draw_target draw_target = {
    .ctx = &draw_ctx, .zl = &draw_zl, .vram = draw_vram, .vram_size = sizeof draw_vram,
    .parts = draw_parts,
};

static void draw_begin(void)
{
    vdp1_zsort_begin(&draw_zl, draw_cmds, draw_next, 1024, 1000, 0, 3);
    draw_target.n_parts = 0;
    draw_target.n_gouraud = 0;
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

/* Texture descriptors, pixels and all eight fog levels. */
static void print_sprite_textures(const struct tex_state *tex, unsigned first, unsigned last)
{
    if (tex->n_sprite < last) abort();
    for (unsigned id = first; id <= last; id++) {
        const struct tex_entry *e = &tex->sprite[id - 1];
        unsigned bytes = (e->size >> 8) * (e->size & 255u) * 4u;
        printf("%u %u %u %u %u\n", e->srca, e->size, e->colr,
               crc32(draw_vram + e->srca * 8, bytes), crc32(draw_vram + e->colr * 8, 256));
    }
}

/* One of the textures print_sprite_textures prints? Models have sprites of their own. */
static int billboard_texture(const struct stage_play *sp, uint16_t srca)
{
    static const uint16_t ranges[3][2] = { { ITEM_TEX_FIRST, ITEM_TEX_LAST }, { 0x181, 0x18A }, { 0x218, 0x220 } };
    for (int r = 0; r < 3; r++) {
        if ((r == 1 && sp->gs.stage != 0) || (r == 2 && sp->gs.stage != 6)) continue;
        for (unsigned id = ranges[r][0]; id <= ranges[r][1]; id++)
            if (sp->tex.sprite[id - 1].srca == srca) return 1;
    }
    return 0;
}

static void print_billboards(const struct stage_play *sp, int tick)
{
    if ((tick & 3) == 0) {
        unsigned addr = sp->tex.sprite[CHIP_TEX_ID - 1].colr * 8;
        printf("%d %u\n", tick, crc32(draw_vram + addr, 256));
    }
    for (unsigned i = 0; i < draw_zl.count; i++) {
        const struct vdp1_cmd *c = &draw_cmds[i];
        if ((c->ctrl & 15) == 1 && billboard_texture(sp, c->srca))
            printf("%d %u %u %u %u %u %u %u %u %u %u\n", tick, c->ctrl, c->pmod, c->colr,
                   c->srca, c->size, (uint16_t)c->xa, (uint16_t)c->ya, (uint16_t)c->xc,
                   (uint16_t)c->yc, ((uint32_t)c->z_bucket << 16) | c->fine_z);
    }
}

/* Attract an item in isolation so unrelated effects cannot consume RNG draws. */
static void print_flight(struct stage_play *sp, int star)
{
    struct obj_sys *sys = &sp->gs.objs;
    struct obj_body *pl = &sp->pl_obj->b;
    sp->gs.draw_pass = 0;
    sp->rng = 0x1234567;
    pl->work0[6] = star;
    pl->work0[7] = 1;
    pl->x = 0x10000;
    pl->y = 0x20000;
    pl->z = 0x30000;
    int failed;
    struct obj_node *item = obj_alloc(sys, OBJ_LIST_STAGE, &failed);
    if (failed) abort();
    item->handler_id = star ? 0x06042B50u : 0x06042850u;
    sp->spawn.bind(item, 0, sp);
    item->b.x = 0x12ABCD;
    item->b.y = -0x1A4321;
    item->b.z = 0x37A29;
    item->handler(sys, item, sp); /* init */
    item->handler(sys, item, sp); /* attract */
    int idx = sys->lists[OBJ_LIST_EFFECT].tail_idx;
    if (idx < 0 || sys->pool[idx].handler_id != 0x06042D30u) abort();
    struct obj_node *fly = &sys->pool[idx];
    struct obj_body *b = &fly->b;
    for (int i = 0; i < 40 && (b->work64 >> 16) <= 0x4000; i++) {
        pl->x += 0x1234;
        fly->handler(sys, fly, sp);
        printf("%u %u %u %u %d %d %d %d %d %d %d\n", sp->rng, b->work0[0],
               (uint16_t)b->rot_y, b->gfx, b->work64, b->x, b->y, b->z, b->vx, b->vy, b->vz);
    }
    fly->handler(sys, fly, sp);
    if (sys->lists[OBJ_LIST_EFFECT].tail_idx == idx || sp->stars_held != star ||
        sp->chips_held != 1 - star) abort();
}

/* Just like the DS texture cache, distinguish rectangles sharing a
 * source address. Splash Garden's animated materials have such aliases. */
static uint16_t uploaded[65536][4];
static int texture_uploaded(uint16_t srca, uint16_t size)
{
    for (unsigned i = 0; i < 4; i++)
        if (uploaded[srca][i] == size) return size != 0;
    return 0;
}

static void remember_texture(const struct tex_entry *e)
{
    for (unsigned i = 0; i < 4; i++) {
        uint16_t *p = &uploaded[e->srca][i];
        if (!*p || *p == e->size) {
            *p = e->size;
            return;
        }
    }
    abort();
}

/* The DSi's room for a dream's textures beside its landscape's (vdp1_gx.c pack_objects). */
static const struct pack_page ds_pages[3] = { { 512, 512 }, { 256, 256 }, { 128, 256 } };
static struct pack_rect to_pack[1024];
static const uint8_t *to_pack_dots[1024];
static unsigned n_to_pack;
static const uint8_t *fit_vram;

static void fit_texture(const struct tex_entry *e)
{
    unsigned w = (e->size >> 8 & 63) * 8, h = e->size & 255;
    const uint8_t *dots = fit_vram + e->srca * 8;
    if (!w || !h) return;
    for (unsigned i = 0; i < n_to_pack; i++)
        if (to_pack[i].w == w + 1 && to_pack[i].h == h + 1 && !memcmp(to_pack_dots[i], dots, w * h / 2)) return;
    if (n_to_pack == 1024) abort();
    to_pack_dots[n_to_pack] = dots;
    to_pack[n_to_pack] = (struct pack_rect){ .w = (uint16_t)(w + 1), .h = (uint16_t)(h + 1), .id = (uint16_t)n_to_pack };
    n_to_pack++;
}

static void test_textures_fit(struct stage_play *sp, int stage)
{
    static uint8_t taken[3][512 * 512];
    n_to_pack = 0;
    fit_vram = sp->tex.vram;
    sp->plain_enemies = 1;
    live_textures(sp, fit_texture);
    sp->plain_enemies = 0;
    if (stage == 0) for (int i = 0x181; i <= 0x18A; ++i) fit_texture(&sp->tex.sprite[i-1]);
    if (stage == 6) for (int i = 0x218; i <= 0x220; ++i) fit_texture(&sp->tex.sprite[i-1]);
    unsigned left = pack_rects(to_pack, n_to_pack, ds_pages, 3);
    if (left) {
        fprintf(stderr, "stage %d: %u of %u textures don't fit on the DSi\n", stage, left, n_to_pack);
        abort();
    }
    memset(taken, 0, sizeof taken);
    for (unsigned i = 0; i < n_to_pack; i++) {
        const struct pack_rect *r = &to_pack[i];
        const struct pack_page *p = &ds_pages[r->page];
        if (r->x + r->w > p->w || r->y + r->h > p->h) abort();
        for (unsigned y = r->y; y < r->y + r->h; y++)
            for (unsigned x = r->x; x < r->x + r->w; x++)
                if (taken[r->page][y * p->w + x]++) abort();
    }
}

static void require_uploaded(const struct tex_entry *e)
{
    if (!texture_uploaded(e->srca, e->size)) abort();
}

/* Put the player in range of each scripted attack, independently of
 * steering and draw cadence. Check the wind-up, hit tick and knockback. */
static void test_enemy_attack(struct stage_play *sp, const struct stage_files *f,
                              int stage, unsigned id, int chase)
{
    if (!stage_start_in_flight(sp, f, stage)) abort();
    struct obj_sys *sys = &sp->gs.objs;
    struct obj_body *pl = &sp->pl_obj->b;
    struct obj_node *o = obj_alloc(sys, OBJ_LIST_STAGE, NULL);
    o->handler_id = PRG_OVERLAY_BASE + id;
    sp->spawn.bind(o, 0, sp);
    struct obj_body *b = &o->b;
    b->course = pl->course;
    b->x = pl->x;
    b->y = pl->y;
    b->z = pl->z;
    pl->work64 = 0;
    pl->vx = 4 << 16;
    pl->vy = -65536;
    sp->gs.draw_pass = 0;
    o->handler(sys, o, sp);
    int hit_tick = chase ? 34 : 230;
    for (int t = 1; t <= hit_tick; ++t) {
        sp->touch.count = 0;
        b->course_pos = pl->course_pos + ((chase && t > 1) ? -65536 : 65536);
        b->y = pl->y + 65536;
        o->handler(sys, o, sp);
        if (!stage_sprite_frame(sp, b->gfx, b->frame, require_uploaded)) abort();
        if (chase && t == 1 && (b->work0[4] != 4 || b->vx != 5 << 16)) abort();
        if (chase && t == 2 && (b->work0[4] != 8 || b->frame != 0)) abort();
        if (!chase && t == 180 && b->work0[4] != 24) abort();
        if (!chase && t == 210 && b->work0[4] != 4) abort();
        if (player_is_hurt(sp) != (t == hit_tick)) abort();
    }
    if (sp->pl_obj->handler_id != 0x0602543A || pl->vx != (chase ? -0x50000 : -0x40000) ||
        pl->vy != (chase ? 0x50000 : 0x40000)) abort();
}

static void test_grabber(struct stage_play *sp, const struct stage_files *f, int stage, unsigned id)
{
    if (!stage_start_in_flight(sp, f, stage)) abort();
    struct obj_sys *sys = &sp->gs.objs;
    struct obj_body *pl = &sp->pl_obj->b;
    struct obj_node *o = obj_alloc(sys, OBJ_LIST_STAGE, NULL);
    o->handler_id = PRG_OVERLAY_BASE + id;
    o->spawn_slot = 1;
    sp->spawn.slots[0].state = 2;
    sp->spawn.bind(o, 0, sp);
    struct obj_body *b = &o->b;
    b->course = pl->course;
    b->x = pl->x;
    b->y = pl->y + (10 << 16);
    b->z = pl->z;
    b->course_pos = pl->course_pos + 65536;
    pl->work64 = 0;
    sp->gs.draw_pass = 0;
    o->handler(sys, o, sp);
    for (int t = 1; t <= 10; ++t) {
        sp->touch.count = 0;
        o->handler(sys, o, sp);
        if (!stage_sprite_frame(sp, b->gfx, b->frame, require_uploaded)) abort();
        if (b->work0[4] != (t <= 8 ? 3 : t == 9 ? 2 : 4)) abort();
    }
    /* A paraloop interrupts the grab; the points come at the end of its spiral. */
    struct obj_node loop = {0};
    loop.b = *b;
    loop.b.x -= 20 << 16;
    loop.b.vz = 32;
    sp->paraloop = &loop;
    sp->paraloop_live = -1;
    live_tick(sp);
    if (sp->live.enemies != 1 || sp->score.points || (int8_t)b->work0[4] != -34) abort();
    sp->paraloop_live = 0;
    sp->paraloop = NULL;
    for (int t = 0; t < 65; ++t) o->handler(sys, o, sp);
    if (sp->score.points != 200) abort();
    for (int i = sys->lists[OBJ_LIST_STAGE].head_idx; i >= 0; i = sys->pool[i].next_idx)
        if (&sys->pool[i] == o) abort();
}

/* Isolate the objective transitions from steering. Visit each capture with
 * 20 chips, run its absorption timer, and return the Ideya to the palace. */
static void test_live_mares(struct stage_play *sp, const struct stage_files *f, int stage)
{
    if (!stage_start_in_flight(sp, f, stage) || sp->score.points || sp->mare ||
        sp->live.status != LIVE_PLAYING || sp->gs.time_left != 7200) abort();
    /* A press and release between simulation ticks must survive once. */
    live_input(sp, PAD_L, PAD_L);
    live_input(sp, 0, 0);
    live_tick(sp);
    if (sp->gs.pad1.trig != 0x1000 || sp->gs.pad1.held != 0x1000) abort();
    live_tick(sp);
    if (sp->gs.pad1.trig || sp->gs.pad1.held) abort();
    live_tick(sp);
    live_tick(sp);
    struct obj_sys *sys = &sp->gs.objs;
    struct obj_body *pl = &sp->pl_obj->b;
    struct obj_node *palace = sp->palace;
    if (!palace) abort();
    for (int mare = 0; mare < 4; ++mare) {
        if (sp->mare != mare || sp->chips_needed != 20 || sp->dualized >= 0) abort();
        int i = sys->lists[OBJ_LIST_EFFECT].head_idx;
        while (i >= 0 && sys->pool[i].handler_id != 0x0603F238) i = sys->pool[i].next_idx;
        if (i < 0) abort();
        struct obj_node *cap = &sys->pool[i];
        pl->course_pos = cap->b.course_pos;
        pl->course = cap->b.course;
        pl->x = cap->b.x;
        pl->y = cap->b.y - 192 * 65536;
        pl->z = cap->b.z;
        pl->work64 = 0;
        sp->chips_held = 20;
        cap->handler(sys, cap, sp);
        if (cap->handler_id != 0x0603F5CC) abort();
        for (int t = 0; t < 20; ++t) cap->handler(sys, cap, sp);
        if (sp->chips_held || sp->chips_needed || sp->dualized != 1) abort();
        /* the time bonus is given on the next tick */
        if (!(sp->score.event & MARE_CAPTURE_BROKEN)) abort();
        sp->score.event = 0;
        sp->score.points = 1000 * (mare + 1);
        /* No time passes here, so what the Capture threw out is cleared by hand. */
        for (i = sys->lists[OBJ_LIST_EFFECT].head_idx; i >= 0;) {
            struct obj_node *o = &sys->pool[i];
            i = o->next_idx;
            if (o->handler_id != 0x0603F5CC) obj_free(sys, o);
        }
        pl->course_pos = palace->b.course_pos;
        pl->course = palace->b.course;
        pl->x = palace->b.x;
        pl->y = palace->b.y - 80 * 65536;
        pl->z = palace->b.z;
        pl->work64 = 0;
        palace->handler(sys, palace, sp);
        if (sp->gs.time_left != 7200) abort();
    }
    /* NiGHTS waits, then goes up; the clock stands still. */
    if (sp->live.status != LIVE_PLAYING) abort();
    for (int t = 0; t < 400 && sp->live.status == LIVE_PLAYING; ++t) {
        sp->gs.time_left--;
        palace->handler(sys, palace, sp);
    }
    if (sp->live.status != LIVE_CLEAR || sp->mares_done != 4 || pl->y > palace->b.y - 1000 * 65536 ||
        sp->score.points || score_total(sp) != 10000) abort();
    int left = sp->gs.time_left;
    live_tick(sp);
    if (sp->gs.time_left != left || left < 7199) abort();
}

static struct obj_node *spawn_prop(struct stage_play *sp, uint32_t id)
{
    int failed;
    struct obj_node *o = obj_alloc(&sp->gs.objs, OBJ_LIST_STAGE, &failed);
    if (failed) abort();
    o->handler_id = id;
    o->b.z = 448 << 16;
    o->b.work0[4] = 1;
    sp->spawn.bind(o, 0, sp->spawn.bind_user);
    if (!o->handler) abort();
    return o;
}

/* What the object's own handler draws; every texture it names must be in VRAM. */
static unsigned draw_object(struct stage_play *sp, struct obj_node *o)
{
    sp->gs.draw_pass = 1;
    draw_begin();
    o->handler(&sp->gs.objs, o, sp);
    sp->gs.draw_pass = 0;
    if (sp->ms.depth) abort();
    for (unsigned i = 0; i < draw_zl.count; i++)
        if ((draw_cmds[i].ctrl & 15) != 4 && !texture_uploaded(draw_cmds[i].srca, draw_cmds[i].size)) abort();
    return draw_zl.count;
}

/* A missing placement can leave a perfectly valid, shorter command list.
 * Face one known prop per overlay towards the camera and check its material. */
static void test_stage_props(struct stage_play *sp, int stage)
{
    static const struct { uint16_t init, first, last; } cases[] = {
        {0xA954, 388, 407}, {0xDCDC, 420, 450}, {0xD234, 450, 450},
        {0xD880, 385, 386}, {0xDFA0, 387, 393}, {0xAA44, 385, 385},
    };
    int k = stage / 2;
    struct obj_node *prop = spawn_prop(sp, PRG_OVERLAY_BASE + cases[k].init);
    prop->b.rot_y = 0x2100;
    struct mtx_stack saved = sp->ms;
    mtx_init(&sp->ms);
    if (stage == 4) {                   /* drawn by live_scenery */
        draw_begin();
        live_scenery(sp, prop);
    } else {
        prop->handler(&sp->gs.objs, prop, sp);
        draw_object(sp, prop);
    }
    unsigned matches = 0;
    for (unsigned i = 0; i < draw_zl.count; i++) {
        const struct vdp1_cmd *c = &draw_cmds[i];
        if ((c->ctrl & 15) == 4) continue;
        for (unsigned id = cases[k].first; id <= cases[k].last; id++) {
            const struct tex_entry *e = &sp->tex.model[id-1];
            if (e->srca == c->srca && e->size == c->size) {
                require_uploaded(e);
                matches++;
                break;
            }
        }
    }
    if (!matches || sp->ms.depth) abort();
    if (stage != 0 && stage != 6) {
        prop = spawn_prop(sp, 0x060440B8);
        prop->handler(&sp->gs.objs, prop, sp);
        if (draw_object(sp, prop) != 16) abort();
    }
    sp->ms = saved;
    stage_render_ctx(sp, &draw_ctx);
}

/* What a handler that draws for itself draws now, leaving all as it was. */
static uint32_t handler_pose(struct stage_play *sp, struct obj_node *o)
{
    struct obj_node was = *o;
    struct obj_body body = sp->pl_obj->b;
    struct player_state pl = sp->pl;
    unsigned pass = sp->gs.draw_pass;
    if (!draw_object(sp, o)) abort();
    uint32_t crc = crc32((const uint8_t *)draw_cmds, draw_zl.count * sizeof(*draw_cmds));
    *o = was;
    sp->pl_obj->b = body;
    sp->pl = pl;
    sp->gs.draw_pass = (uint8_t)pass;
    return crc;
}

static uint32_t scenery_pose(struct stage_play *sp, const struct obj_node *o)
{
    draw_begin();
    live_scenery(sp, o);
    if (!draw_zl.count || sp->ms.depth) abort();
    return crc32((const uint8_t *)draw_cmds, draw_zl.count * sizeof(*draw_cmds));
}

static void check_scenery_events(struct stage_play *sp, int stage)
{
    struct obj_sys *sys = &sp->gs.objs;
    struct obj_body *pl = &sp->pl_obj->b;
    struct obj_node *o = spawn_prop(sp, 0x0604332C);
    o->b.gouraud = 0x1FC2;
    o->handler(sys, o, sp);
    if (!draw_object(sp, o)) abort();
    for (unsigned i = 0; i < draw_zl.count; i++)
        if (draw_cmds[i].grda < 0x1FC2 || draw_cmds[i].grda >= 0x1FC2+44 || !(draw_cmds[i].pmod & 4)) abort();
    pl->x = pl->y = 0;
    pl->z = o->b.z;
    if (!sp->touch.count || sp->touch.pt[sp->touch.count-1].radius != 90) abort();
    sp->touch.count = 0;
    o->b.draw_flags = 0x14; /* dash through the registered sphere */
    o->handler(sys, o, sp);
    int pieces = 0, chips = 0;
    for (int j = sys->lists[OBJ_LIST_EFFECT].head_idx; j >= 0; ) {
        struct obj_node *f = &sys->pool[j];
        j = f->next_idx;
        if (f->handler_id == 0x06042D30) chips++;
        if (f->handler_id != 0x060436C0) continue;
        pieces++;
        if (!draw_object(sp, f)) abort();
        for (int i = 0; i <= 60 && f->handler_id == 0x060436C0; i++) f->handler(sys, f, sp);
    }
    if (pieces != 19 || chips != 8) abort();
    int n;

    struct obj_node loop = { .b = { .z = 448 << 16, .vz = 32 } };
    sp->paraloop = &loop;
    for (unsigned i = 0; i < 3; ++i) {
        o = spawn_prop(sp, 0x06042E48 + i*20);
        sp->paraloop_live = 0;
        o->handler(sys, o, sp);
        if (draw_object(sp, o)) abort();
        sp->paraloop_live = -1;
        pl->x = 500 << 16;                  /* out of reach */
        for (int tick = 0; tick < 24; ++tick) o->handler(sys, o, sp);
        if (o->b.vx != 65536 || o->b.vy != 65536 || !draw_object(sp, o)) abort();
        pl->x = 0;
        for (int tick = 0; tick < 99 && o->handler_id; ++tick) {
            if (!i && sp->paraloop_bigger) break;
            if (i == 1 && sp->live.attract_ticks) break;
            if (i == 2 && sp->dash_stock == 99) break;
            o->handler(sys, o, sp);
        }
    }
    if (sp->dash_stock != 99 || sp->live.attract_ticks != 300 || sp->paraloop_bigger != 600) abort();
    sp->paraloop = NULL;
    sp->paraloop_live = 0;

    if (stage == 0 || stage == 2) {
        /* Scaled cylinder and unit box. A pass without contact caches
         * the safe position. A side impact restores it and reflects pitch. */
        o = spawn_prop(sp, stage ? 0x060BDEB2 : 0x060BACE6);
        o->handler(sys, o, sp);
        o->b.rot_x = 0x1000;
        pl->x = 180 << 16;
        pl->course_pos = 32 << 16;
        pl->work0[4] = 0x11;
        pl->work0[5] = 0;
        o->handler(sys, o, sp);
        pl->course_pos += 65536;
        sp->trail[255].x = pl->x;
        sp->trail[255].y = pl->y;
        sp->trail[255].z = pl->z;
        pl->x = 30 << 16;
        o->handler(sys, o, sp);
        if (pl->course_pos != (32 << 16) || pl->rot_z != -0x1100 ||
            sp->pl.pitch_ang != -0x1100 || sp->pl.inertia_ang != -0x1100) abort();
    }
    if (stage == 2 || stage == 4 || stage == 10) {
        o = spawn_prop(sp, stage == 2 ? 0x060BDF54 : stage == 4 ? 0x060BD924 : 0x060BAD10);
        o->handler(sys, o, sp);
        o->b.frame = 64;
        sp->gs.draw_pass = 0;
        for (int i = 0; i < 32; ++i) o->handler(sys, o, sp);
        if (o->b.y != (16 << 16)) abort();
        for (int i = 0; i < 64; ++i) o->handler(sys, o, sp);
        if (o->b.y != -(16 << 16)) abort();
    }
    if (stage == 4) {
        o = spawn_prop(sp, 0x060BD234);
        o->b.draw_flags = 0x14;
        o->handler(sys, o, sp);
        struct obj_node *burst = &sys->pool[sys->lists[OBJ_LIST_EFFECT].tail_idx];
        if (burst->handler_id != 0x060BD4CC) abort();
        sp->gs.draw_pass = 1;
        draw_begin();
        burst->handler(sys, burst, sp);
        if (draw_zl.count != 16 || sp->ms.depth) abort();
        for (int j = 0; j < 16; ++j)
            if (!texture_uploaded(draw_cmds[j].srca, draw_cmds[j].size)) abort();
        sp->gs.draw_pass = 0;
        for (int i = 0; i < 30; ++i) burst->handler(sys, burst, sp);
        sp->gs.draw_pass = 1;
        n = sys->count;
        burst->handler(sys, burst, sp);
        if (sys->count != n-1) abort();
        o = spawn_prop(sp, 0x060B0DF0);
        o->handler(sys, o, sp);
        if (o->handler_id != 0x060B0F10) abort();
        o->b.x = 0;
        o->b.z = 448 << 16;
        o->b.y = 320 << 16;
        o->b.rot_y = 0;
        struct obj_node *grip = &sys->pool[be16(o->b.work0+12)];
        grip->b.y = 0;
        uint32_t straight = scenery_pose(sp, o);
        grip->b.work16 = 80;
        if (scenery_pose(sp, o) == straight) abort();
        grip->b.work16 = 0;
        if (scenery_pose(sp, o) != straight) abort();
    }
    if (stage == 6) {
        o = spawn_prop(sp, 0x060BD574);
        o->handler(sys, o, sp);
        int16_t phase = w0_s16(o, 6);
        sp->gs.draw_pass = 0;
        for (int i = 0; i < 16; ++i) o->handler(sys, o, sp);
        if (w0_s16(o, 6) != (int16_t)(phase + 0x4000)) abort();
        sp->gs.draw_pass = 1;
        if (!draw_object(sp, o)) abort();
    }
    if (stage == 4) {
        o = spawn_prop(sp, 0x060BDAAC);
        o->handler(sys, o, sp);
        if (!draw_object(sp, o)) abort();
    }
    if (stage == 8) {
        o = spawn_prop(sp, 0x060BDFA0);
        o->b.course = pl->course = 7;
        o->b.course_pos = 0x8A20000;
        o->b.y = 256 << 16;
        o->handler(sys, o, sp);
        pl->course_pos = o->b.course_pos - (32 << 16);
        pl->y = 150 << 16;
        pl->vx = pl->vy = 0;
        o->handler(sys, o, sp);
        if (o->handler_id != CANNON_IDLE) abort(); /* outside the capture wedge */
        pl->course_pos = o->b.course_pos - (32 << 16);
        pl->y = 65 << 16;
        o->handler(sys, o, sp);
        if (o->handler_id != CANNON_PULL || !(sp->pl.flags & PLAYER_MOVE_LOCK)) abort();
        sp->gs.draw_pass = 0;
        for (int i = 0; i < 16; ++i) o->handler(sys, o, sp);
        if (o->handler_id != CANNON_TURN || pl->y != 200 << 16 ||
            pl->course_pos != o->b.course_pos) abort();
        for (int i = 0; i < 16; ++i) o->handler(sys, o, sp);
        if (o->handler_id != CANNON_WAIT || o->b.frame || be16(o->b.work0+2)) abort();
        uint32_t closed = handler_pose(sp, o);
        for (int i = 0; i < 19; ++i) o->handler(sys, o, sp);
        if (!(sp->pl.flags & PLAYER_MOVE_LOCK)) abort();
        o->handler(sys, o, sp);
        if (o->handler_id != CANNON_FIRE || sp->pl.flags & PLAYER_MOVE_LOCK ||
            sp->pl.dash_timer != 30 || pl->rot_z != -0x3000) abort();
        for (int i = 0; i < 4; ++i) o->handler(sys, o, sp);
        if (handler_pose(sp, o) == closed) abort();
        for (int i = 0; i < 32 && o->handler_id == CANNON_FIRE; ++i) o->handler(sys, o, sp);
        if (o->handler_id != CANNON_IDLE) abort();

        o = spawn_prop(sp, GATE_INIT);
        o->handler(sys, o, sp);
        o->b.course_pos = pl->course_pos + (4 << 16);
        uint32_t open = handler_pose(sp, o);
        o->handler(sys, o, sp);
        if (o->handler_id != GATE_HOLD || !(sp->pl.flags & PLAYER_MOVE_LOCK)) abort();
        for (int i = 0; i < 11; ++i) {
            sp->gs.draw_pass = i & 1;
            o->handler(sys, o, sp);
        }
        if (!(sp->pl.flags & PLAYER_MOVE_LOCK) || handler_pose(sp, o) == open) abort();
        o->handler(sys, o, sp);
        if (sp->pl.flags & PLAYER_MOVE_LOCK || o->handler_id != GATE_RELEASE) abort();
        struct obj_node *push = &sys->pool[sys->lists[OBJ_LIST_EFFECT].tail_idx];
        if (push->handler_id != 0x060BDF04) abort();
        int32_t start = pl->course_pos;
        for (int i = 0; i < 16; ++i) push->handler(sys, push, sp);
        if (pl->course_pos - start != 272 << 16) abort();
        o = spawn_prop(sp, 0x060BD1E4);
        o->handler(sys, o, sp);
        if (o->handler_id != 0x060BD200) abort();
    }
    if (stage == 10) {
        o = spawn_prop(sp, 0x060BB4C6);
        if (o->b.rot_y != 0x5555 || be32(o->b.work0+8) != 0x060BB790 ||
            (o->b.y & 0xFFFFFF) != 0xA00000) abort();
        o = spawn_prop(sp, 0x060BB514);
        if (o->b.rot_y != 0x4000 || be32(o->b.work0+8) != 0x060BB7AC ||
            (o->b.y & 0x7FFFFF) != 0x280000) abort();
    }
}

/* At a shade of 24, the Saturn adds exactly eight levels. The DSi's
 * brighter palette must reproduce that result without any modulation. */
static void check_highlights(const struct tex_state *t)
{
    for (unsigned id = 218; id <= t->n_model; ++id) {
        unsigned addr = 8u * t->model[id-1].colr;
        if (addr + 32 > TEX_VRAM_SIZE) continue;
        uint16_t lit[16];
        struct tex_gains gains;
        tex_highlight(t->vram + addr, lit, &gains);
        for (unsigned c = 0; c < 3; ++c) {
            if (gains.channel[c][24] != 31) abort();
            for (int j = 1; j < 32; j++)
                if (gains.channel[c][j] < gains.channel[c][j-1]) abort();
            for (unsigned j = 0; j < 16; ++j) {
                unsigned v = (be16(t->vram + addr + j*2) >> (c*5)) & 31;
                if (((lit[j] >> (c*5)) & 31u) != (v > 23 ? 31 : v+8)) abort();
            }
        }
    }
}

static void panel_same(const struct panel *kept, struct panel *fresh, const struct stage_play *sp,
                       const struct panel_art *art)
{
    panel_init(fresh, sp, art);
    if (fresh->n_colours == 256) abort();       /* some would not be right */
    for (unsigned i = 0; i < PANEL_W * PANEL_H; i++) {
        unsigned x = i % PANEL_W, y = i / PANEL_W;
        if (kept->colours[kept->dots[y][x]] != fresh->colours[fresh->dots[y][x]]) {
            fprintf(stderr, "panel: %u,%u is not as drawn anew\n", x, y);
            abort();
        }
    }
}

/* How many of the palace's own players (player_obj_p2) there are. */
static int companions(const struct stage_play *sp)
{
    const struct obj_sys *sys = &sp->gs.objs;
    int n = 0;
    for (int i = sys->lists[OBJ_LIST_MANAGER].head_idx; i >= 0; i = sys->pool[i].next_idx) {
        uint32_t id = sys->pool[i].handler_id;
        n += id == 0x060221B0 || id == 0x06022208 || id == 0x060222A0 || id == 0x06022152;
    }
    return n;
}

/* NiGHTS comes back with a mare's Ideya, everything running: the freed child must be
 * seen once, for a while, and nothing drawn may lack its texture. */
static uint8_t child_texture[65536];
static void note_child(void *user, unsigned id)
{
    child_texture[((struct stage_play *)user)->tex.model[id - 1].srca] = 1;
}

static void note_nights(void *user, unsigned id)
{
    child_texture[((struct stage_play *)user)->tex.model[id - 1].srca] = 0;
}

static void test_live_child(struct stage_play *sp, const struct stage_files *f, int stage)
{
    if (!stage_start_in_flight(sp, f, stage)) abort();
    stage_render_ctx(sp, &draw_ctx);
    sp->draw = &draw_target;
    player_form_textures(&sp->mem, player_stage_child(stage), note_child, sp);
    player_form_textures(&sp->mem, 0, note_nights, sp);
    for (int t = 0; t < 8; t++) live_tick(sp);
    if (!sp->palace || !sp->p2.obj) abort();
    struct obj_body *pl = &sp->pl_obj->b, *palace = &sp->palace->b;
    pl->course_pos = palace->course_pos;
    pl->course = palace->course;
    pl->x = palace->x;
    pl->y = palace->y - 80 * 65536;
    pl->z = palace->z;
    pl->work64 = 0;
    sp->dualized = 1;
    int seen = 0, changes = 0, was = 0, pictures = 0;
    for (int t = 0; t < 300; t++) {
        draw_begin();
        draw_zl.budget = 758;
        draw_ctx.tick_count = sp->gs.tick_count;
        int draw = sp->gs.draw_pass;
        live_tick(sp);
        if (!draw) continue;
        pictures++;
        int child = 0;
        for (unsigned k = 0; k < draw_zl.count; k++) {
            const struct vdp1_cmd *c = &draw_cmds[k];
            if ((c->ctrl & 15) == 4) continue;
            if (!texture_uploaded(c->srca, c->size)) abort();
            child += child_texture[c->srca];
        }
        seen += child != 0;
        changes += (child != 0) != was;
        was = child != 0;
    }
    printf("stage %d: child in %d of %d pictures, %d changes, mare %d\n", stage, seen, pictures, changes, sp->mare);
    if (sp->mare != 1 || seen < 30 || changes != 2 || was || companions(sp) != 1) abort();
}

/* The pad's directions, by the eighth of a turn from the camera's (dpad_octant in player.c). */
static unsigned way(const struct stage_play *sp, int32_t x, int32_t z)
{
    static const unsigned ways[8] = { PAD_RIGHT, PAD_DOWN | PAD_RIGHT, PAD_DOWN, PAD_DOWN | PAD_LEFT,
                                      PAD_LEFT, PAD_UP | PAD_LEFT, PAD_UP, PAD_UP | PAD_RIGHT };
    const struct obj_body *b = &sp->pl_obj->b;
    int16_t turn = (int16_t)(math_atan2(x - b->x, b->z - z) - sp->cam.yaw);
    return ways[(uint16_t)(turn + 0x1000) >> 13];
}

/* The dream as the Saturn begins it: the opening, then the child is led to the palace and is NiGHTS.
 * Whatever is drawn meanwhile must be loaded, and the second screen kept up. */
static void test_real_start(struct stage_play *sp, const struct stage_files *f, int stage,
                            const struct panel_art *art)
{
    static struct panel panel, fresh;
    if (!stage_start_in_flight(sp, f, stage)) abort();
    const int32_t x = sp->pl_obj->b.x, z = sp->pl_obj->b.z;
    if (!stage_start_live(sp, f, stage)) abort();
    stage_render_ctx(sp, &draw_ctx);
    sp->draw = &draw_target;
    sp->live.panel = 1;
    panel_init(&panel, sp, art);
    unsigned tick = 0, walked = 0, flown = 0, most = 0;
    for (; tick < 3000 && flown < 120; tick++) {
        unsigned keys = sp->pl.flags & PLAYER_INPUT_LOCK ? 0 : flown ? PAD_RIGHT : way(sp, x, z);
        live_input(sp, keys, tick ? 0 : keys);
        draw_begin();
        draw_zl.budget = 758;
        draw_ctx.tick_count = sp->gs.tick_count;
        int draw = sp->gs.draw_pass;
        live_tick(sp);
        if (getenv("WALK") && tick % 60 == 0)
            fprintf(stderr, "s%d t%u open%d mode%d w7 %02x at %d %d %d to %d %d yaw %04x cam %04x keys %04x time %d\n", stage, tick, sp->opening_state, sp->pl.mode,
                    sp->pl_obj->b.work0[7], sp->pl_obj->b.x >> 16, sp->pl_obj->b.y >> 16, sp->pl_obj->b.z >> 16, x >> 16, z >> 16, (uint16_t)sp->pl_obj->b.rot_y, (uint16_t)sp->cam.yaw, keys, sp->gs.time_left);
        int child = (sp->pl_obj->b.work0[7] & 0x70) != 0;
        if (child) walked = tick;
        else flown++;
        if (!draw) continue;
        panel_draw(&panel, sp);
        if (tick % 100 == 0) panel_same(&panel, &fresh, sp, art);
        if (draw_zl.count > most) most = draw_zl.count;
        for (unsigned k = 0; k < draw_zl.count; k++) {
            struct vdp1_cmd *c = &draw_cmds[k];
            if ((c->ctrl & 15) != 4 && !texture_uploaded(c->srca, c->size)) {
                fprintf(stderr, "stage %d on foot: tick %u missing %04x size %04x\n", stage, tick, c->srca, c->size);
                abort();
            }
        }
    }
    if (flown < 120 || most >= 757 || sp->gs.time_left > 7200 || sp->gs.time_left < 7200 - 240) {
        fprintf(stderr, "stage %d: the child isn't NiGHTS: walked %u, time %d, most %u\n", stage, walked, sp->gs.time_left, most);
        abort();
    }
    printf("stage %d on foot: %u ticks to the palace, at most %u commands\n", stage, walked, most);
}

static void play_live(struct stage_play *sp, struct stage_files *f, int stage, int pattern)
{
    if (!stage_start_in_flight(sp, f, stage)) abort();
    if (sp->gs.demo.mode || sp->gs.demo.buf || sp->gs.demo_mode || sp->cw.demo_mode ||
        sp->pl.mode != PLAYER_MODE_FLIGHT || sp->gs.time_left != 7200) abort();
    stage_render_ctx(sp, &draw_ctx);
    sp->draw = &draw_target;
    if (pattern == 0) test_textures_fit(sp, stage);
    live_textures(sp, remember_texture);
    for (unsigned i = ITEM_TEX_FIRST; i <= ITEM_TEX_LAST; ++i) remember_texture(&sp->tex.sprite[i-1]);
    if (stage == 0) for (int i = 0x181; i <= 0x18A; ++i) remember_texture(&sp->tex.sprite[i-1]);
    if (stage == 6) for (int i = 0x218; i <= 0x220; ++i) remember_texture(&sp->tex.sprite[i-1]);
    if (!pattern) {
        check_highlights(&sp->tex);
        test_stage_props(sp, stage);
        mtx_init(&sp->ms);
        check_scenery_events(sp, stage);
        if (!stage_start_in_flight(sp, f, stage)) abort();
        stage_render_ctx(sp, &draw_ctx);
        sp->draw = &draw_target;
    }
    int32_t start = sp->pl_obj->b.course_pos;
    unsigned prev = 0, high = 0, empty = 0, drops = 0;
    unsigned tick = 0;
    sp->live.status = LIVE_PAUSED;
    live_tick(sp);
    if (sp->gs.time_left != 7200 || sp->gs.play_time) abort();
    sp->live.status = LIVE_PLAYING;
    /* The second screen, kept up part by part (and the first one without its counts). */
    static struct panel panel, fresh;
    static struct panel_art art;
    static const char *const art_files[5] = {
        DISC "files/0NIGHTS", DISC "prs/PLTEX.BIN", DISC "prs/SELECTH.BIN", DISC "prs/SELECT.BIN", DISC "prs/SELECT_S.BIN",
    };
    struct panel_file read[5];
    for (int i = 0; i < 5; i++) {
        uint32_t size;
        read[i].p = slurp(art_files[i], &size);
        read[i].size = size;
    }
    if (!panel_art_read(&art, &(struct panel_files){ read[0], read[1], read[2], read[3], read[4] })) abort();
    for (int i = 0; i < 5; i++) free((void *)read[i].p);
    panel_init(&panel, sp, &art);
    sp->live.panel = pattern & 1;
    unsigned best = 0;
    for (; tick < 7400 && sp->live.status == LIVE_PLAYING; ++tick) {
        if (sp->score.points > best) best = sp->score.points;
        unsigned keys = PAD_RIGHT;
        if (tick % 150 < 45) keys |= PAD_A;
        if (pattern == 1) keys |= tick % 240 < 120 ? PAD_UP : PAD_DOWN;
        if (pattern == 2) keys = tick % 480 < 240 ? PAD_LEFT | PAD_L : PAD_RIGHT | PAD_R;
        if (pattern == 3) keys = 0;
        if (pattern == 4) keys = ((tick/35)%2 ? PAD_UP : PAD_DOWN) | PAD_LEFT | PAD_B;
        live_input(sp, keys, keys & ~prev);
        prev = keys;
        draw_begin();
        draw_zl.budget = 758;
        draw_ctx.tick_count = sp->gs.tick_count;
        int draw = sp->gs.draw_pass;
        live_tick(sp);
        if (tick == 0 && pattern == 0 && (sp->gs.pad1.trig != 0x48 || !sp->pl.dash_timer)) abort();
        if (tick == 1 && sp->gs.pad1.trig) abort();
        if (!draw) continue;
        panel_draw(&panel, sp);
        if (tick % 600 == 0 || sp->live.status != LIVE_PLAYING) panel_same(&panel, &fresh, sp, &art);
        if (draw_zl.count > high) high = draw_zl.count;
        if (!draw_target.n_parts) ++empty;
        if (draw_zl.count >= 757) ++drops;
        for (unsigned k = 0; k < draw_zl.count; k++) {
            struct vdp1_cmd *c = &draw_cmds[k];
            if ((c->ctrl & 15) != 4 && !texture_uploaded(c->srca, c->size)) {
                fprintf(stderr, "tick %u missing %04x ctrl %04x\n", tick, c->srca, c->ctrl);
                abort();
            }
        }
        if (tick == 181 && pattern == 0 && start == sp->pl_obj->b.course_pos) abort();
    }
    if (companions(sp) != 1) { fprintf(stderr, "%d companions\n", companions(sp)); abort(); }
    if (empty || drops || !high || sp->gs.demo.mode || sp->gs.demo.buf) abort();
    /* The time is up at 7200: NiGHTS falls, and is the child. */
    if (pattern == 3 && (tick != 7400 || sp->live.status != LIVE_PLAYING ||
                         !(sp->pl_obj->b.work0[7] & 0x70) || sp->score.points)) abort();
    if (pattern == 0 && (tick <= 3600 || !sp->live.rings || !best ||
                         start == sp->pl_obj->b.course_pos)) abort();
    printf("stage %d pattern %d t%u status%d score%u chips%d stars%d rings%u kills%u max%u empty%u drops%u\n",
           stage, pattern, tick, sp->live.status, sp->score.points, sp->chips_held, sp->stars_held,
           sp->live.rings, sp->live.enemies, high, empty, drops);
    if (pattern == 3) {
        test_real_start(sp, f, stage, &art);
        static const unsigned grab[] = {0x9390, 0, 0xBDDC, 0, 0, 0x8B4C};
        static const unsigned strike[] = {0, 0, 0xB71C, 0xC5A4, 0xB540, 0};
        static const unsigned chase[] = {0, 0xC7AE, 0, 0, 0xBC56, 0x942E};
        if (grab[stage/2]) test_grabber(sp, f, stage, grab[stage/2]);
        if (strike[stage/2]) test_enemy_attack(sp, f, stage, strike[stage/2], 0);
        if (chase[stage/2]) test_enemy_attack(sp, f, stage, chase[stage/2], 1);
        test_live_mares(sp, f, stage);
        test_live_child(sp, f, stage);
    }
}

static void print_scenery(struct stage_play *sp)
{
    draw_ctx.far_clip = draw_ctx.far_clip_obj = 0x03000000;
    for (int i = 0; i < 5; i++) {
        draw_begin();
        mtx_init(&sp->ms);
        struct obj_body b = {
            .y = (i < 2 ? 100 : 152) << 16, .z = 448 << 16,
            .rot_y = i * 0x2100, .anim_timer = i & 1,
        };
        if (sp->gs.stage == 8) {
            struct obj_node prop = { .handler_id = i < 3 ? 0x060BDFA0 : GATE_INIT };
            sp->spawn.bind(&prop, 0, sp->spawn.bind_user);
            if (!prop.handler) abort();
            prop.handler(&sp->gs.objs, &prop, sp);
            prop.b.x = 0;
            prop.b.y = 64 << 16;
            prop.b.z = b.z;
            prop.b.rot_y = b.rot_y;
            prop.b.rot_x = -0x1000;
            prop.b.frame = (int16_t)((i-2)*0x1800);
            prop.b.gfx = (i+1)*0xC000;
            memset(prop.b.work0, 0, 8);
            prop.b.work0[4] = 1;
            uint32_t bent = i < 3 ? 0x06098868 : 0x060AE9EC;
            prop.b.work16 = (int16_t)(bent >> 16);
            prop.b.color = (uint16_t)bent;
            prop.handler_id = i < 3 ? CANNON_FIRE : GATE_RELEASE;
            sp->gs.draw_pass = 1;
            sp->pl_obj->b.work0[6] = 0;     /* the child would end the shot */
            prop.handler(&sp->gs.objs, &prop, sp);
        } else if (i < 2) {
            struct obj_node palace = { .b = b };
            sp->gs.draw_pass = 1;
            palace_draw(sp, &palace, 0);
        } else {
            struct obj_node cap = { .b = b, .handler_id = i == 4 ? 0x0603F5CC : 0x0603F238 };
            cap.b.gfx = (i == 2 ? 0 : i == 3 ? 0x14678 : 0x34567) + (i == 4 ? 0xFFF : 0xCCC);
            int32_t s, c;
            math_sincos((int16_t)(cap.b.gfx >> 1), &s, &c);
            int32_t bob = -s * 32;      /* work0+0: the bob, +4: scale 1, +10: every petal */
            for (int k = 0; k < 4; k++) cap.b.work0[k] = (uint8_t)(bob >> (24 - 8*k));
            cap.b.work0[5] = 1;
            cap.b.work0[10] = 7;
            cap.b.work0[12] = 0xFF;     /* the wings' turn: -170 */
            cap.b.work0[13] = 0x56;
            sp->capture_pose.poses = i == 4 ? 0x060400B0 : 0x06040094;
            sp->capture_pose.at = (int32_t)cap.b.gfx;
            capture_draw(sp, &cap);
        }
        if (sp->ms.depth || !draw_zl.count) abort();
        printf("%u\n", draw_zl.count);
        for (unsigned j = 0; j < draw_zl.count; j++) {
            const struct vdp1_cmd *c = &draw_cmds[j];
            printf("%d %d %d %d %d %d %d %d\n", c->xa, c->ya, c->xb, c->yb,
                   c->xc, c->yc, c->xd, c->yd);
        }
    }
}

static void cmd_stage(char **a, const char *mode)
{
    struct stage_files f;
    memset(&f, 0, sizeof(f));
    f.nights = slurp(a[0], &f.nights_size);
    f.prg = slurp(a[1], &f.prg_size);
    uint8_t *grd_buf = slurp(a[2], &f.grd_size);
    f.grd = grd_buf;
    f.grd_mut = grd_buf;
    f.plmot = slurp(a[3], &f.plmot_size);
    if (strcmp(mode, "live") != 0) f.demo = slurp(a[4], &f.demo_size);
    f.rd_hdr = slurp(a[5], &f.rd_hdr_size);
    f.pcomh = slurp(a[6], &f.pcomh_size);
    f.pltex = slurp(a[7], &f.pltex_size);
    f.pcom = slurp(a[8], &f.pcom_size);
    f.rd = slurp(a[9], &f.rd_size);
    f.vdp1_vram = draw_vram;
    int stage = atoi(a[10]), loading = atoi(a[11]);
    static struct stage_play sp;
    if (strcmp(mode, "live") == 0) {
        play_live(&sp, &f, stage, atoi(a[12]));
        return;
    }
    if (strcmp(mode, "shading") == 0) {
        if (!stage_start_in_flight(&sp, &f, stage)) abort();
        memset(draw_vram, 0, sizeof draw_vram);
        tex_load_shading(&sp.tex, stage);
        fwrite(draw_vram, 1, sizeof draw_vram, stdout);
        if (!stage) {
            for (unsigned tick = 1; tick <= 64; tick++) {
                tex_animate_shading(&sp.tex, tick);
                tex_palace_shading(&sp.tex, tick, 1);
                fwrite(draw_vram + 0xD818, 1, 32, stdout);
            }
        }
        return;
    }
    stage_demo_init(&sp, &f, (uint8_t)stage, loading);
    if (strcmp(mode, "flight") == 0) {
        print_flight(&sp, atoi(a[12]));
        return;
    }
    int items = strcmp(mode, "items") == 0;
    stage_render_ctx(&sp, &draw_ctx);
    sp.draw = &draw_target;
    if (strcmp(mode, "scenery") == 0) {
        print_scenery(&sp);
        return;
    }
    if (items) {
        print_sprite_textures(&sp.tex, ITEM_TEX_FIRST, ITEM_TEX_LAST);
        if (stage == 0) print_sprite_textures(&sp.tex, 0x181, 0x18A);
        if (stage == 6) print_sprite_textures(&sp.tex, 0x218, 0x220);
    } else {
        print_state(&sp, "S");
    }
    int ticks = atoi(a[12]);
    for (int t = 0; t < ticks; t++) {
        draw_begin();
        stage_tick(&sp);
        if (items) print_billboards(&sp, t);
        else print_state(&sp, "T");
    }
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
    } else if (strcmp(argv[1], "spiral") == 0) {
        cmd_spiral();
    } else if (argc >= 15 && (strcmp(argv[1], "stage") == 0 || strcmp(argv[1], "items") == 0 ||
                              strcmp(argv[1], "scenery") == 0 || strcmp(argv[1], "shading") == 0 ||
                              strcmp(argv[1], "flight") == 0 || strcmp(argv[1], "live") == 0)) {
        cmd_stage(argv + 2, argv[1]);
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
    "obj", "game", "fade", "anim", "player", "camera", "mtx", "model", "sprite", "ground", "terrain",
    "spawn", "stage", "wind", "score", "rings", "capture", "objects", "switched", "solids", "items", "alife", "enemies", "dream_enemies", "boosters", "palace", "night", "museum", "live", "scenery", "player_draw", "light", "tex", "sfx", "sfx_near", "panel", "scores", "panel_art", "pack", "front_shrink",
    "boss", "boss_valley")]


def build_harness(tmpdir):
    src = os.path.join(tmpdir, "harness.c")
    exe = os.path.join(tmpdir, "harness")
    with open(src, "w") as f:
        f.write(HARNESS_C)
    c_files = [src] + PORT_SOURCES
    cmd = ["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror",
           f"-I{PORT_COMMON}", f'-DDISC="{os.path.dirname(PRS_DIR)}/"'] + c_files + ["-o", exe]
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


def stage_files(stage):
    from sh2sys import demo_trace
    return [os.path.join(FILES_DIR, "0NIGHTS"),
            os.path.join(PRS_DIR, NORMAL_STAGE_PRG[stage]),
            os.path.join(PRS_DIR, "GRD%s.BIN" % GRD_STEMS[stage]),
            os.path.join(PRS_DIR, "PLMOT.BIN"),
            os.path.join(PRS_DIR, demo_trace.DEMO_FILES[stage] + ".BIN"),
            os.path.join(PRS_DIR, "RD%dPH.BIN" % (stage // 2 + 1)),
            os.path.join(PRS_DIR, "PCOMH.BIN"),
            os.path.join(PRS_DIR, "PLTEX.BIN"),
            os.path.join(PRS_DIR, "PCOM.BIN"),
            os.path.join(PRS_DIR, "RD%dP.BIN" % (stage // 2 + 1))]


def alife_file(stage):
    """The dream's Nightopians, which the harnesses take apart from the rest."""
    return os.path.join(PRS_DIR, "AL%dP.BIN" % (stage // 2 + 1))


def test_stage_shading(exe):
    """Compare every Gouraud table, including chained and high addresses."""
    import test_model_port as m
    for stage in GRD_STEMS:
        files = stage_files(stage)
        e = m.new_emulator()
        for addr, idx in [(0x06080000, 6), (0x06098000, 5), (0x060B0000, 1)]:
            with open(files[idx], "rb") as f:
                e.write(addr, f.read())
        e.w8(m.ADDR_GBR + 20, stage)
        e.call(0x060114EC)
        actual = subprocess.check_output([exe, "shading", *files, str(stage), "20", "0"])
        expected = bytearray(e.sys.vdp1)
        if stage == 0:
            from sh2sys.saturn import SENTINEL
            o = m.ADDR_OBJ_SCRATCH
            e.write(o, bytes(80))
            for _ in range(64):
                e.w32(m.ADDR_GBR - 0x400, SENTINEL)
                e.call(0x0603D48E, r1=o)
                expected.extend(e.sys.vdp1[0xD818:0xD838])
        assert actual == expected, stage


def test_scenery(exe, stage):
    """Compare projected vertices in submission order, before shading and Z sort."""
    import test_model_port as m
    from sh2sys.saturn import SENTINEL

    files = stage_files(stage)
    lines = iter(subprocess.check_output([exe, "scenery", *files, str(stage), "20", "0"],
                                         text=True).splitlines())
    e = m.new_emulator()
    for addr, idx in [(0x06080000, 6), (0x06098000, 5), (0x060B0000, 1)]:
        with open(files[idx], "rb") as f:
            e.write(addr, f.read())
    m.emu_set_aspect(e, 0)
    e.w16(m.ADDR_GBR + 190, 256)
    e.w32(m.ADDR_GBR + 784, 0x03000000)
    e.w32(m.ADDR_GBR + 788, 0x03000000)
    e.w8(m.ADDR_GBR + 110, 1)
    o = m.ADDR_OBJ_SCRATCH
    for i in range(5):
        m.emu_begin_list0(e, 758)
        e.call(m.ADDR_MTX_INIT)
        e.write(o, bytes(80))
        e.w32(o + 52, (100 if i < 2 else 152) << 16)
        e.w32(o + 56, 448 << 16)
        e.w16(o + 24, i * 0x2100)
        e.w32(o + 4, 65536)
        e.w16(o + 16, 256)
        # Both draw blocks return through the handler's saved PR.
        e.w32(m.ADDR_GBR - 0x400, SENTINEL)
        if stage == 8:
            cannon = i < 3
            e.w32(o + 52, 64 << 16)
            e.w16(o + 22, -0x1000)
            e.w16(o + 20, (i-2)*0x1800)
            e.w32(o + 16, 0x06098868 if cannon else 0x060AE9EC)
            e.w32(o + 12, 0x06098980)
            e.w32(o + 44, (i+1)*0xC000)
            e.call(0x06041D08, r1=o, r6=0x060BE350 if cannon else 0x060BDF48,
                   r13=0x06098994 if cannon else 0x060AEA00, r14=2 if cannon else 1,
                   r4=0x060F5C24 if cannon else 0x060F5744)
            e.w32(m.ADDR_GBR - 0x400, SENTINEL)
            e.call(0x060BE0DC if cannon else 0x060BDDBA, r1=o)
        elif i < 2:
            e.w8(o + 15, i)
            e.call(0x0603E098, r1=o)  # Palace, after the palette update
        else:
            phase = (0, 0x14678, 0x34567)[i - 2] + (0xFFF if i == 4 else 0xCCC)
            e.w8(o + 10, 7)
            e.w16(o + 12, -170)
            e.w32(o + 44, phase)
            e.call(e.r32(0x0603F3D0), r0=phase >> 1)  # math_sin
            e.w32(o, -e.sys.r[10] * 32)
            e.call(0x0603F1EC, r1=o, r6=0x060400B0 if i == 4 else 0x06040094,
                   r13=0x060886CC, r14=7, r4=0x060F48F8)
            e.call(0x0603FCD4, r1=o)
        start = m.ADDR_LIST0_BASE + 3 * 32
        count = (e.r32(m.ADDR_GBR + 92) - start) // 32
        actual = int(next(lines))
        assert count == actual, (i, count, actual)
        for j in range(count):
            expected = tuple(_s16(e.r16(start + j * 32 + k)) for k in range(12, 28, 2))
            got = tuple(map(int, next(lines).split()))
            assert expected == got, (i, j, expected, got)


def fly(exe, stage, pattern):
    cmd = [exe, "live", *stage_files(stage), str(stage), "20", str(pattern)]
    line = subprocess.check_output(cmd, text=True)
    return int(line.split("kills")[1].split()[0])


def test_live_flight(exe, jobs):
    """Exercise all stages with no replay, past the one-minute demo limit."""
    from concurrent.futures import ThreadPoolExecutor
    with ThreadPoolExecutor(jobs) as pool:
        defeats = sum(pool.map(lambda flight: fly(exe, *flight),
                               [(stage, pattern) for stage, *_ in NORMAL_STAGES for pattern in range(5)]))
    assert defeats, "no enemies defeated in live flight"


def test_enemy_spiral(exe, nights_bytes):
    """Check all 64 ticks of a paraloop catch in both directions."""
    s = make_sys(nights_bytes)
    enemy, loop = 0x060F4100, 0x060F4000
    s.wr(0x060F3090, 4, loop)
    for i, v in enumerate((21, 37, 51)):
        s.wr(loop+48+i*4, 4, v << 16)
    cases = [(0x394321, 0x515689, -0x1A231, 0, -1),
             (-0x257124, 0x218764, 0x456372, 0x1E00, 1),
             (0x218763, -0x228742, 0x723451, -0x2000, -1),
             (0x046531, 0x194857, 0x567812, 0x4000, 1)]
    data = "".join("%d %d %d %d %d\n" % case for case in cases)
    lines = subprocess.check_output([exe, "spiral"], input=data, text=True).splitlines()
    assert len(lines) == len(cases)*64
    for j, (x, y, z, yaw, turn) in enumerate(cases):
        s.wr(loop+24, 2, yaw & 0xFFFF)
        s.wr(loop+18, 2, turn & 0xFFFF)
        s.wr(enemy+22, 2, 256)
        s.wr(enemy+26, 2, 0)
        for i, v in enumerate((x, y, z)):
            s.wr(enemy+48+i*4, 4, v & 0xFFFFFFFF)
        s.call(0x0603C4E2, r1=enemy)
        for tick in range(64):
            s.call(0x0603C594, r1=enemy)
            expected = (*(_s32(s.rd(enemy+i, 4)) for i in (48, 52, 56)),
                        _s16(s.rd(enemy+26, 2)), s.rd(enemy+22, 2), s.rd(enemy+60, 4))
            got = tuple(map(int, lines[64*j + tick].split()))
            assert expected == got, (j, tick, expected, got)


def test_item_flight(exe, nights_bytes):
    """Check both branches of the axis selection and every step of the spiral."""
    player, item = 0x060F4000, 0x060F4100
    for star, init in enumerate((0x06042A90, 0x06042CC8)):
        out = subprocess.check_output([exe, "flight"] + stage_files(0) + ["0", "20", str(star)],
                                      text=True).splitlines()
        s = make_sys(nights_bytes)
        s.call(ADDR_OBJ_INIT)
        s.wr(ADDR_PLAYER_OBJ_PTR, 4, player)
        s.wr(ADDR_GBR + 752, 4, 0x1234567)
        s.wr(player + 6, 1, star)
        for i, coord in enumerate((0x12ABCD, -0x1A4321, 0x37A29)):
            s.wr(player + 48 + i * 4, 4, (i + 1) << 16)
            s.wr(item + 48 + i * 4, 4, coord & 0xFFFFFFFF)
        s.call(0x060429E0, r1=item, r2=init, r3=0x1FF)
        fly = s.r[3]
        expected = []
        while s.rd(fly + 64, 2) <= 0x4000:
            assert len(expected) < 40
            s.wr(player + 48, 4, s.rd(player + 48, 4) + 0x1234)
            s.call(0x06042D30 if expected else init, r1=fly)
            expected.append((s.rd(ADDR_GBR + 752, 4), s.rd(fly, 1), s.rd(fly + 24, 2),
                             s.rd(fly + 44, 4),
                             *(_s32(s.rd(fly + off, 4)) for off in (64, 48, 52, 56, 32, 36, 40))))
        assert [tuple(map(int, line.split())) for line in out] == expected, f"flight {star}"


def test_billboards(exe, stage):
    """Compare pickup and scenery textures and the scaled VDP1 commands
    through a full 18-frame star cycle in Forest, where both items are
    visible at the start. No random flight or other chip effects here."""
    import zlib
    from sh2sys.stage import StageSys, TAP
    s = StageSys(stage)
    ticks = 150 if stage == 4 else 16
    out = subprocess.check_output(
        [exe, "items"] + stage_files(stage) + [str(stage), str(s.loading_frames), str(ticks)],
        text=True).splitlines()
    got = [tuple(map(int, line.split())) for line in out]
    expected = []
    ids = list(range(99, 113))
    if stage == 0:
        ids.extend(range(0x181, 0x18B))
    if stage == 6:
        ids.extend(range(0x218, 0x221))
    for tex_id in ids:
        entry = 0x060EE800 + 8 * (tex_id - 1)
        src, size, colr = (s.rd(entry + offset, 2) for offset in (0, 2, 4))
        n = (size >> 8) * (size & 255) * 4
        pixels = s.vdp1[src * 8:src * 8 + n]
        palette = s.vdp1[colr * 8:colr * 8 + 256]
        expected.append((src, size, colr, zlib.crc32(pixels), zlib.crc32(palette)))

    palette_addr = s.rd(0x060EEB60 + 4, 2) * 8
    commands = []

    def insert(s):
        # vdp1_zsort_insert: r1 object, r3 command, r6 unshifted depth
        if s.rd(s.r[1] - 4, 4) in (0x06042868, 0x06042B70, 0x0603D108, 0x0603D170):
            words = tuple(s.rd(s.r[3] + i, 2) for i in (0, 4, 6, 8, 10, 12, 14, 20, 22))
            commands.append((s.ticks, *words, s.r[6] >> 3))
        return TAP

    def on_tick(s, tick):
        if tick % 4 == 0:
            expected.append((tick, zlib.crc32(s.vdp1[palette_addr:palette_addr + 256])))
        expected.extend(commands)
        commands.clear()

    s.hooks[0x0601F1EC] = insert
    s.play(on_tick, ticks)
    assert len(got) == len(expected), f"stage {stage} items: {len(got)} records, expected {len(expected)}"
    for i, (a, b) in enumerate(zip(got, expected)):
        assert a == b, f"stage {stage} item record {i}: port {a}, SH-2 {b}"
    return sum(len(row) == 11 for row in expected)


def replay_one(exe, stage, ticks):
    """Runs the demo in the game (tools/sh2sys, cached) and in the port from
    the same start. Returns (ticks matched, ticks compared, first divergence
    or None, then the same two for the player's draw: the light manager, the
    morph buffers, the parts drawn and their Gouraud colours); the start state
    counts as tick -1."""
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    from sh2sys import demo_trace
    start, recs = demo_trace.record(stage, ticks)
    files = stage_files(stage)
    out = subprocess.check_output(
        [exe, "stage"] + files + [str(stage), str(start["loading_frames"]), str(len(recs))],
        text=True).splitlines()
    assert len(out) == len(recs) + 1, f"stage {stage} replay output truncated"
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
    return matched, len(recs), div, d_matched, d_div


# Both the simulation state and the player draw match the full replays.
# The Forest grabber cuts the trail at tick 3448, preventing a spurious
# paraloop at 3487 (also checked through test_sfx_port's call trace).
EXACT_TICKS = {stage: 3600 for stage, *_ in NORMAL_STAGES}
EXACT_DRAW_TICKS = EXACT_TICKS.copy()


def test_demo_replay(exe, ticks, jobs):
    from concurrent.futures import ProcessPoolExecutor
    stages = [st for st, _name, _prg, _demo in NORMAL_STAGES]
    with ProcessPoolExecutor(max_workers=jobs) as pool:
        futs = [pool.submit(replay_one, exe, st, ticks) for st in stages]
        return [(st, f.result()) for st, f in zip(stages, futs)]


PARTS = ("functions", "scenery", "live", "items", "replay")


def run_functions(exe, args):
    n_obj = test_obj(exe, args.nights)
    print(f"  [PASS] obj_*: {n_obj} differential checks exact")
    n_demo = test_demo_input(exe, args.nights, ticks=600)
    print(f"  [PASS] game_demo_step (func_0602FD70): {n_demo} ticks across 6 DEMOs exact")
    n_anim = test_anim(exe, args.nights)
    print(f"  [PASS] anim_step (func_06029B94): {n_anim} motion ticks (45 joints + root) exact")
    n_path = test_paths(exe, args.nights)
    print(f"  [PASS] path_eval & path_place_obj: {n_path} queries across 6 stages exact")
    n_math = test_math_vel_cam(exe, args.nights)
    print(f"  [PASS] math/vel/cam (atan2, angle_step, func_06024612, cam): {n_math} checks exact")
    n_ground = test_ground(exe)
    print(f"  [PASS] ground heights and surface (func_0601030C, func_06010BA0): {n_ground} points exact")
    n_sp_steps, n_sp_objs = test_spawn(exe, args.nights)
    print(f"  [PASS] stage spawner (func_060111D0, func_06011538/158C): {n_sp_steps} steps ({n_sp_objs} stage objs) exact")
    test_enemy_spiral(exe, args.nights)
    print("  [PASS] enemy paraloop spirals (func_0603C4E2, func_0603C594) exact over 256 ticks")


def run_scenery(exe, args):
    test_stage_shading(exe)
    print("  [PASS] all six stage Gouraud uploads match func_060114EC")
    test_scenery(exe, 4)
    test_scenery(exe, 8)
    print("  [PASS] palace, Capture, cannon and gate vertices exact in ten poses")


def run_live(exe, args):
    test_live_flight(exe, args.jobs)
    print("  [PASS] 30 live flights, 9 scripted enemy encounters, all 24 mare transitions and the freed child")


def run_items(exe, args):
    from concurrent.futures import ProcessPoolExecutor
    test_item_flight(exe, args.nights)
    print("  [PASS] attracted chip and star flight (func_06042D30) with matched seeds")
    with ProcessPoolExecutor(max_workers=args.jobs) as pool:
        commands = sum(pool.map(test_billboards, [exe] * len(GRD_STEMS), GRD_STEMS))
    print(f"  [PASS] billboards: pickup textures, chip palettes and {commands} commands across 6 stages exact")


def run_replay(exe, args):
    for stage, (matched, total, div, d_matched, d_div) in test_demo_replay(exe, args.replay_ticks, args.jobs):
        name = [n for st, n, _p, _d in NORMAL_STAGES if st == stage][0]
        for what, got, floor, dv in (("", matched, EXACT_TICKS, div),
                                     (" draw:", d_matched, EXACT_DRAW_TICKS, d_div)):
            line = f"  DEMO{stage:02d} ({name}){what} start state and {got}/{total} ticks exact"
            if dv:
                t, field, off, g, c = dv
                line += f"; first divergence at tick {t}: {field}+{off}: game {g}, C {c}"
            want = min(floor[stage], total)
            assert got >= want, f"DEMO{stage:02d} regressed: {got} < {want} ticks exact\n{line}"
            print("  [PASS]" + line[1:])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--replay-ticks", type=int, default=3600,
                    help="60 Hz ticks per DEMO to replay (default 3600, the whole demo)")
    ap.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 4)
    ap.add_argument("--part", choices=PARTS, action="append",
                    help="run only this part (may be given again); the parts don't depend on each other")
    args = ap.parse_args()

    t0 = time.monotonic()
    with open(os.path.join(FILES_DIR, "0NIGHTS"), "rb") as f:
        nights_bytes = f.read()

    with tempfile.TemporaryDirectory() as tmpdir:
        exe = build_harness(tmpdir)

        args.nights = nights_bytes
        for part in args.part or PARTS:
            globals()["run_" + part](exe, args)

    dt = time.monotonic() - t0
    print(f"ALL GAME PORT TESTS PASSED ({dt:.2f}s)")


if __name__ == "__main__":
    main()
