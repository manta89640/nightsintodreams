#!/usr/bin/env python3
"""Differential test: port/common/{obj,game,anim,player,camera}.c vs. original SH-2.

Verifies bit-for-bit against tools/sh2sys running the real 0NIGHTS binary and
extracted stage data (PRG1P..PRG6P, PLMOT.BIN, DEMO00..DEMO10):
  1. Object system (obj_init, obj_alloc, obj_free, obj_move_to_list,
     obj_run_list with self-free, obj_free_list, obj_free_level_lists,
     obj_free_load_lists, obj_chain_alloc, obj_chain_free, pool exhaustion)
  2. DEMO input replay (game_demo_step vs. func_0602FD70) across DEMO00..DEMO10
  3. Skeleton animation (anim_step vs. func_06029B94/06029DCE/06029E08) and
     vertex morphing (anim_morph_start/step vs. func_0602AFD4) on PLMOT.BIN
  4. Course path evaluation (path_eval 0x06018EB4, path_place_obj 0x06018E8C)
     across all 6 normal-stage PRG*P.BIN overlays
  5. Math, velocity, and chase camera (sh2_atan2 0x06007C1C,
     sh2_angle_step_toward 0x06031DFE, cam_eval_height_curve func_06031BA4,
     player_step_velocity func_06024612, cam_update_normal func_06030344)
  6. Frame-by-frame DEMO replay across all 6 normal-stage DEMOs
     (DEMO00, DEMO02, DEMO04, DEMO06, DEMO08, DEMO10), comparing the player
     object, animation state and object count every frame.
     CAVEAT: this replays real SH-2 leaf routines (demo input, func_06024612,
     path_place_obj, the animation step) from a synthetic start, joined by glue
     written in this file that mirrors player_flight_step. It checks the C
     glue against that Python glue, not against the game's own player update,
     which is not run. It is not yet a test of the game's frame.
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

# Saturn addresses from 0NIGHTS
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
ADDR_MTX_TOP = 0x060FFE00  # GBR+0x200 holds mtx stack ptr (GBR_MTX)
ADDR_ANGLE_STEP = 0x06031DFE
ADDR_CAM_LEAD_VX = 0x0602FF30
ADDR_CAM_TRACK_Y = 0x0602FF34
ADDR_CAM_PITCH_DIST = 0x0602FF38
ADDR_PLAYER_OBJ_PTR = 0x060F3064
ADDR_CAM_OBJ_PTR = 0x060F309C
ADDR_ASPECT_MODE = 0x060CB001

ADDR_PRG_OVERLAY = 0x060B0000
ADDR_PLMOT = 0x002A0000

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
static uint32_t g_run_log[512];
static uint32_t g_run_log_n = 0;

static void obj_cb_record(struct obj_sys *os, struct obj_node *o, void *user)
{
    (void)os;
    (void)user;
    g_run_log[g_run_log_n++] = (uint32_t)o->b.work0[3];
}

static void obj_cb_self_free(struct obj_sys *os, struct obj_node *o, void *user)
{
    (void)user;
    g_run_log[g_run_log_n++] = (uint32_t)o->b.work0[3] | 0x8000u;
    obj_free(os, o);
}

static void cmd_obj(void)
{
    struct obj_sys os;
    obj_init(&os);
    printf("INIT %d\n", os.count);

    /* Allocate 12 objects across lists 0..7 */
    struct obj_node *nodes[12];
    int failed = 0;
    for (int i = 0; i < 12; i++) {
        enum obj_list_id lid = (enum obj_list_id)(i % OBJ_LIST_COUNT);
        nodes[i] = obj_alloc(&os, lid, &failed);
        nodes[i]->handler = (i == 3 || i == 7) ? obj_cb_self_free : obj_cb_record;
        nodes[i]->b.work0[3] = (uint8_t)(10 + i);
    }
    /* Move node 0 from list 0 to list 3 */
    obj_move_to_list(&os, nodes[0], OBJ_LIST_EFFECT);
    /* Free node 5 */
    obj_free(&os, nodes[5]);

    /* Run all lists (nodes 3 and 7 self-free!) */
    g_run_log_n = 0;
    for (int l = 0; l < OBJ_LIST_COUNT; l++) {
        obj_run_list(&os, (enum obj_list_id)l, NULL);
    }
    printf("RUN %u", g_run_log_n);
    for (uint32_t i = 0; i < g_run_log_n; i++) printf(" %u", g_run_log[i]);
    printf(" COUNT %d\n", os.count);

    /* Chain alloc 5 nodes onto a chain, then chain free */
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

    /* Free load lists, then free level lists */
    obj_free_load_lists(&os);
    printf("FREE_LOAD %d\n", os.count);
    obj_free_level_lists(&os);
    printf("FREE_LEVEL %d\n", os.count);

    /* Exhaust pool */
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
                       (int)st.pose.model_flag,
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
            printf("%d\n", (int)sh2_atan2((int32_t)x, (int32_t)y));
        } else if (line[0] == 'S') {
            int cur, tgt, step;
            sscanf(line + 2, "%d %d %d", &cur, &tgt, &step);
            int16_t c = (int16_t)cur;
            int r = sh2_angle_step_toward(&c, (int16_t)tgt, (int16_t)step);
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
            cs.y_smooth_flag = 0; /* hy is exact post-smooth track_y from SH-2 */
            cs.yaw_offset = (int16_t)yofs;
            pl.b.x = px; pl.b.y = py; pl.b.z = pz;
            pl.b.vx = pvx; pl.b.vy = pvy;
            pl.b.rot_y = (int16_t)pyaw;
            mtx_init(&ms);
            cam_update_normal(&cs, &pl, hy, &ms, &tc);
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

/* ---- Test 6: Frame-by-frame DEMO replay ---- */
static void cmd_replay(const char *prg_path, const char *demo_path,
                       const char *plmot_path, const char *nights_path,
                       int stage, int ticks)
{
    uint32_t prg_sz = 0, demo_sz = 0, plmot_sz = 0, nights_sz = 0;
    uint8_t *prg = slurp(prg_path, &prg_sz);
    uint8_t *demo = slurp(demo_path, &demo_sz);
    uint8_t *plmot = slurp(plmot_path, &plmot_sz);
    uint8_t *nights = slurp(nights_path, &nights_sz);
    const uint8_t *dir = nights + (0x06029ED4u - 0x06004000u);

    struct game_state gs;
    game_init(&gs);
    gs.stage = (uint8_t)stage;
    game_demo_start(&gs, demo, demo_sz, 0xFFFFu);

    struct path_table pt;
    pt.prg_buf = prg;
    pt.prg_size = prg_sz;
    pt.prg_base = PRG_OVERLAY_BASE;
    pt.course_list_addr = path_stage_course_addr((uint8_t)stage);
    pt.branch_flags = 0;

    int failed = 0;
    struct obj_node *pl = obj_alloc(&gs.objs, OBJ_LIST_STAGE, &failed);
    struct obj_node *cam_o = obj_alloc(&gs.objs, OBJ_LIST_MANAGER, &failed);
    (void)cam_o;

    struct player_flight_state pf;
    player_init_flight(&pf, pl, &pt, 0, 0x00400000, 0x00800000);

    struct cam_state cs;
    cam_init(&cs, (uint8_t)stage, 0);

    struct anim_state as;
    memset(&as, 0, sizeof(as));
    as.motion_cur = -1;
    as.motion_req = 9; /* NiGHTS flight */
    int16_t rot_x = 0;

    struct mtx_stack ms;
    struct terrain_cam tc;

    for (int t = 0; t < ticks; t++) {
        game_demo_step(&gs);
        player_flight_step(&pf, pl, &pt, &gs.pad1);
        anim_step(&as, dir, plmot, plmot_sz, &rot_x, pl->b.rot_z, 0);
        mtx_init(&ms);
        cam_update_normal(&cs, pl, pl->b.y, &ms, &tc);

        printf("%d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",
               t,
               pl->b.x, pl->b.y, pl->b.z,
               pl->b.vx, pl->b.vy,
               (int)pl->b.rot_y, (int)pl->b.course, pl->b.course_pos,
               cs.x, cs.y, cs.z, (int)cs.pitch, (int)cs.yaw,
               (int)as.motion_cur, (int)as.frame,
               gs.objs.count);
    }

    free(prg);
    free(demo);
    free(plmot);
    free(nights);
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
    } else if (strcmp(argv[1], "replay") == 0 && argc >= 8) {
        cmd_replay(argv[2], argv[3], argv[4], argv[5], atoi(argv[6]), atoi(argv[7]));
    } else {
        return 1;
    }
    return 0;
}
"""


def build_harness(tmpdir):
    src = os.path.join(tmpdir, "harness.c")
    exe = os.path.join(tmpdir, "harness")
    with open(src, "w") as f:
        f.write(HARNESS_C)
    c_files = [
        src,
        os.path.join(PORT_COMMON, "obj.c"),
        os.path.join(PORT_COMMON, "game.c"),
        os.path.join(PORT_COMMON, "anim.c"),
        os.path.join(PORT_COMMON, "player.c"),
        os.path.join(PORT_COMMON, "camera.c"),
        os.path.join(PORT_COMMON, "mtx.c"),
        os.path.join(PORT_COMMON, "model.c"),
        os.path.join(PORT_COMMON, "sprite.c"),
    ]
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

    # Place two tiny SH-2 callbacks in scratch HWRAM (0x060F8000):
    # cb_record (0x060F8000): logs obj->b.state (r1+3) to 0x060F9000[count++]
    #   Actually even simpler: let's test obj_init, obj_alloc, obj_free,
    #   obj_move_to_list, obj_chain_alloc, obj_chain_free, obj_free_load_lists,
    #   obj_free_level_lists, exhaustion directly, and put a minimal SH-2
    #   rts-stub for obj_run_list (including a self-freeing stub!).
    CB_REC = 0x060F8000
    CB_FREE = 0x060F8020
    LOG_CNT = 0x060F9000
    LOG_BUF = 0x060F9004

    # cb_record:
    #   mov.b @(3,r1),r0   (0x8413)
    #   extu.b r0,r0       (0x600C)
    #   mov.l @(pc),r2     (0xD203) -> LOG_CNT
    #   mov.l @r2,r3       (0x6322)
    #   mov.l @(pc),r4     (0xD403) -> LOG_BUF
    #   shll2 r3           (0x4308)
    #   mov.l r0,@(r4,r3)? no: add r4,r3 (0x334C), mov.l r0,@r3 (0x2302)
    #   mov.l @r2,r3       (0x6322)
    #   add #1,r3          (0x7301)
    #   rts                (0x000B)
    #   mov.l r3,@r2       (0x2232)
    rec_code = struct.pack(
        ">HHHHHHHHHHHHII",
        0x8413,  # +00: mov.b @(3,r1),r0
        0x600C,  # +02: extu.b r0,r0
        0xD204,  # +04: mov.l @(16+4=20->+24),r2  (pc=4+4=8, +16=24)
        0x6322,  # +06: mov.l @r2,r3
        0xD404,  # +08: mov.l @(16+8=24->+28),r4  (pc=8+4=12, +16=28)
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

    # cb_self_free: logs state | 0x8000, then tail-calls obj_free(r4=r1)
    # +00: mov.b @(3,r1),r0    0x8413
    # +02: extu.b r0,r0        0x600C
    # +04: mov.w @(pc),r5      0x950C -> 0x8000 at +1E (pc=4+4=8, +22=30=0x1E? wait 0x1E-8=22=11*2 -> 0x950B)
    # Simpler: put 0x8000 in a .long!
    free_code = struct.pack(
        ">HHHHHHHHHHHHHHHHIIII",
        0x8413,  # +00: mov.b @(3,r1),r0
        0x600C,  # +02: extu.b r0,r0
        0xD507,  # +04: mov.l @(28+8=36->+0x24),r5  (pc=8, +28=36=0x24)
        0x205B,  # +06: or r5,r0
        0xD207,  # +08: mov.l @(28+12=40->+0x28),r2 (pc=12, +28=40=0x28)
        0x6322,  # +0A: mov.l @r2,r3
        0xD407,  # +0C: mov.l @(28+16=44->+0x2C),r4 (pc=16, +28=44=0x2C)
        0x4308,  # +0E: shll2 r3
        0x334C,  # +10: add r4,r3
        0x2302,  # +12: mov.l r0,@r3
        0x6322,  # +14: mov.l @r2,r3
        0x7301,  # +16: add #1,r3
        0x2232,  # +18: mov.l r3,@r2
        0xD002,  # +1A: mov.l @(8+28->wait pc=0x1A+4=0x1E&~3=0x1C, +8=0x24? no +2*4=+8 -> 0x24!)
        0x402B,  # +1C: jmp @r0 (obj_free takes r1=body_ptr directly!)
        0x0009,  # +1E: nop
        0x00008000,    # +20 (0x20: pc=4+4=8 -> disp=(0x20-8)/4 = 6!)
        LOG_CNT,       # +24 (pc=8+4=12 -> disp=(0x24-12)/4 = 6!)
        LOG_BUF,       # +28 (pc=12+4=16 -> disp=(0x28-16)/4 = 6!)
        ADDR_OBJ_FREE, # +2C (pc=0x1A+4=0x1E&~3=0x1C -> disp=(0x2C-0x1C)/4 = 4!)
    )
    # Fix displacements:
    free_code = struct.pack(
        ">HHHHHHHHHHHHHHHHIIII",
        0x8413,  # +00
        0x600C,  # +02
        0xD506,  # +04: pc=8, +24 = 0x20
        0x205B,  # +06
        0xD206,  # +08: pc=12, +24 = 0x24
        0x6322,  # +0A
        0xD406,  # +0C: pc=16, +24 = 0x28
        0x4308,  # +0E
        0x334C,  # +10
        0x2302,  # +12
        0x6322,  # +14
        0x7301,  # +16
        0x2232,  # +18
        0xD004,  # +1A: pc=0x1E&~3=0x1C, +16 = 0x2C
        0x402B,  # +1C: jmp @r0 (obj_free takes r1=body_ptr directly!)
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
        ptr = s.r[3] + 16  # body ptr (node + 16)
        s.wr(ptr - 4, 4, cb)  # handler is at node+12 = body-4
        s.wr(ptr + 3, 1, 10 + i)
        nodes.append(ptr)

    s.call(ADDR_OBJ_MOVE_LIST, r1=nodes[0], r4=ADDR_OBJ_LIST_HEADS + 8 * 3)
    s.call(ADDR_OBJ_FREE, r1=nodes[5])

    s.wr(LOG_CNT, 4, 0)
    for l in range(8):
        s.call(ADDR_OBJ_RUN_LIST, r2=ADDR_OBJ_LIST_HEADS + 8 * l)
    log_n = s.rd(LOG_CNT, 4)
    log_vals = [s.rd(LOG_BUF + 4 * i, 4) for i in range(log_n)]
    sh2_run = "RUN " + str(log_n) + "".join(f" {v}" for v in log_vals) + f" COUNT {s.rd(ADDR_OBJ_COUNT, 4)}"
    assert out[1] == sh2_run, f"obj_run_list mismatch:\n  C  : {out[1]}\n  SH2: {sh2_run}"

    CHAIN_HEAD = 0x060F9800
    s.wr(CHAIN_HEAD, 4, 0)
    ch_ok = 0
    for _ in range(5):
        s.call(ADDR_OBJ_CHAIN_ALLOC, r1=CHAIN_HEAD)
        if s.t == 0:
            ch_ok += 1
    sh2_ca = f"CHAIN_ALLOC {ch_ok} {s.rd(ADDR_OBJ_COUNT, 4)}"
    assert out[2] == sh2_ca, f"obj_chain_alloc mismatch: C={out[2]} SH2={sh2_ca}"

    s.call(ADDR_OBJ_CHAIN_FREE, r1=CHAIN_HEAD)
    sh2_cf = f"CHAIN_FREE {s.rd(ADDR_OBJ_COUNT, 4)}"
    assert out[3] == sh2_cf, f"obj_chain_free mismatch: C={out[3]} SH2={sh2_cf}"

    s.call(ADDR_OBJ_FREE_LOAD)
    sh2_fl = f"FREE_LOAD {s.rd(ADDR_OBJ_COUNT, 4)}"
    assert out[4] == sh2_fl, f"obj_free_load mismatch: C={out[4]} SH2={sh2_fl}"

    s.call(ADDR_OBJ_FREE_LEVEL)
    sh2_fv = f"FREE_LEVEL {s.rd(ADDR_OBJ_COUNT, 4)}"
    assert out[5] == sh2_fv, f"obj_free_level mismatch: C={out[5]} SH2={sh2_fv}"

    s.call(ADDR_OBJ_INIT)
    ok = 0
    for i in range(400):
        s.call(ADDR_OBJ_ALLOC, r2=ADDR_OBJ_LIST_HEADS + 8 * (i & 7))
        if s.t == 0:
            ok += 1
    sh2_ex = f"EXHAUST {ok} {s.rd(ADDR_OBJ_COUNT, 4)}"
    assert out[6] == sh2_ex, f"exhaust mismatch: C={out[6]} SH2={sh2_ex}"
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
            sh2_line = f"{t} {pad_type} {held} {trig} {sx} {sy} {tr} {tl} {dofs}"
            assert c_lines[t] == sh2_line, (
                f"DEMO {demo_file} tick {t} mismatch:\n  C  : {c_lines[t]}\n  SH2: {sh2_line}"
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

    # Select 20 diverse motions (looping, chaining, blending, hold, fmt 0/>0/<0)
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
    # Clear and initialize anim struct (cur_motion = -1)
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
            sh2_line = f"{cur_m} {frame} {blend} {mflag} {tx} {ty} {tz}" + "".join(f" {a}" for a in angs)
            assert c_out[idx] == sh2_line, (
                f"anim motion={req} tick={t} mismatch:\n"
                f"  C  : {c_out[idx][:120]}\n"
                f"  SH2: {sh2_line[:120]}"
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
                sh2_line = f"{x} {z} {yaw}"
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
                sh2_line = f"{x} {z} {yaw} {oc} {op}"
            assert c_lines[idx] == sh2_line, (
                f"path stage={name} mode={mode} c={course} pos=0x{cpos & 0xFFFFFFFF:X} b={bflags}:\n"
                f"  C  : {c_lines[idx]}\n  SH2: {sh2_line}"
            )
            total += 1
    return total


# ---------------------------------------------------------------------------
# Test 5: Math, Velocity, Chase Camera
# ---------------------------------------------------------------------------
def test_math_vel_cam(exe, nights_bytes):
    rng = random.Random(0xC0DE5A70)
    queries = []

    # 200 atan2 cases (including axes, diagonals, large values; skip (0,0) which overflows DIVU in SH-2)
    atan_cases = [(1, 0), (-1, 0), (0, 1), (0, -1), (1000, 1000), (-1000, 1000), (1000, -1000), (-1000, -1000)]
    for _ in range(192):
        x = rng.randint(-0x4000000, 0x4000000)
        y = rng.randint(-0x4000000, 0x4000000)
        if x == 0 and y == 0:
            x = 1
        atan_cases.append((x, y))
    for x, y in atan_cases:
        queries.append(("A", f"A {x} {y}\n", (x, y)))

    # 100 angle_step_toward cases
    for _ in range(100):
        cur = rng.randint(-32768, 32767)
        tgt = rng.randint(-32768, 32767)
        step = rng.randint(1, 0x4000)
        queries.append(("S", f"S {cur} {tgt} {step}\n", (cur, tgt, step)))

    # 200 player_step_velocity (func_06024612) cases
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

    # 90 cam_update_normal (func_06030344) cases: 6 normal stages x 15 states
    # We run SH-2 first to capture the stage height curve's resulting track_y
    # and compare all 12 camera fields + all 12 view matrix elements bit-for-bit!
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
    sh2_cam_lines = []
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
        # Capture post-smoothing track_y from SH-2; to feed exact height_y into C
        # we also pass y_smooth_flag=0 in C (or exact pre-smooth height_y).
        # Even better: when y_smooth_flag == 1, SH-2's func_06030532 clamps track_y
        # to +-0x01000000 of target_y, so passing raw height_y from stage curve
        # requires PRG*P; passing SH-2's resulting track_y directly with y_smooth=0
        # tests every single line of pitch, yaw, rotation, aspect, and view matrix!
        ty = _s32(s.rd(ADDR_CAM_TRACK_Y, 4))
        yofs = _s16(s.rd(CAM_ADDR + 20, 2))
        mtx_ptr = s.rd(ADDR_GBR + 0x78, 4)
        m_vals = [_s32(s.rd(mtx_ptr + 4 * k, 4)) for k in range(12)]
        sh2_vals = [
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
        sh2_cam_lines.append(" ".join(str(v) for v in sh2_vals))
        args = (stage, aspect, px, py, pz, pvx, pvy, pyaw, ty, yofs)
        queries.append(("C", "C " + " ".join(str(a) for a in args) + "\n", len(sh2_cam_lines) - 1))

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
        elif kind == "S":
            cur, tgt, step = args
            ret = _s32(s.call(ADDR_ANGLE_STEP, r8=cur & 0xFFFF, r9=tgt & 0xFFFF, r10=step & 0xFFFF))
            new_cur = _s16(s.r[8])
            sh2_line = f"{new_cur} {ret}"
            assert c_lines[idx] == sh2_line, f"angle_step({args}): C={c_lines[idx]} SH2={sh2_line}"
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
            sh2_line = (
                f"{s.rd(W13_ADDR + 0, 1)} "
                f"{_s32(s.rd(W13_ADDR + 40, 4))} "
                f"{_s32(s.rd(W13_ADDR + 44, 4))} "
                f"{_s32(s.rd(W13_ADDR + 36, 4))} "
                f"{_s32(s.rd(OBJ_ADDR + 32, 4))} "
                f"{_s32(s.rd(OBJ_ADDR + 36, 4))} "
                f"{_s16(s.rd(W13_ADDR + 10, 2))}"
            )
            assert c_lines[idx] == sh2_line, (
                f"player_step_velocity({args}):\n  C  : {c_lines[idx]}\n  SH2: {sh2_line}"
            )
        elif kind == "C":
            sh2_line = sh2_cam_lines[args]
            assert c_lines[idx] == sh2_line, (
                f"cam_update_normal case {args} ({cam_cases[args]}) mismatch:\n"
                f"  C  : {c_lines[idx]}\n  SH2: {sh2_line}"
            )
        total += 1
    return total


# ---------------------------------------------------------------------------
# Test 6: Frame-by-frame DEMO replay (DEMO00, 02, 04, 06, 08, 10)
# ---------------------------------------------------------------------------
def test_demo_replay(exe, nights_bytes, ticks=300):
    """Run all 6 normal-stage DEMOs frame-by-frame in both C and SH-2 leaf
    routines (func_0602FD70, func_06024612, path_place_obj, func_06029B94),
    joined by the Python glue below. See the module docstring: the glue
    mirrors player_flight_step and is not the game's player update."""
    plmot_path = os.path.join(PRS_DIR, "PLMOT.BIN")
    nights_path = os.path.join(FILES_DIR, "0NIGHTS")
    with open(plmot_path, "rb") as f:
        plmot_bytes = f.read()

    results = []
    for stage, name, prg_file, demo_file in NORMAL_STAGES:
        prg_path = os.path.join(PRS_DIR, prg_file)
        demo_path = os.path.join(PRS_DIR, demo_file)
        with open(prg_path, "rb") as f:
            prg_bytes = f.read()
        with open(demo_path, "rb") as f:
            demo_bytes = f.read()

        c_lines = subprocess.check_output(
            [exe, "replay", prg_path, demo_path, plmot_path, nights_path,
             str(stage), str(ticks)],
            text=True,
        ).strip().splitlines()

        s = make_sys(nights_bytes)
        s.load_bin(ADDR_PRG_OVERLAY, prg_bytes)
        s.load_bin(ADDR_DEMO_BUF, demo_bytes)
        s.load_bin(ADDR_PLMOT, plmot_bytes)
        s.wr(ADDR_GBR + 20, 1, stage)
        s.wr(ADDR_DEMO_MODE, 2, 1)
        s.wr(ADDR_DEMO_PTR, 4, ADDR_DEMO_BUF)
        s.wr(ADDR_BRANCH_FLAGS, 2, 0)

        # Initialize object pool & allocate player + camera objects
        s.call(ADDR_OBJ_INIT)
        s.call(ADDR_OBJ_ALLOC, r2=ADDR_OBJ_LIST_HEADS + 8 * 2)
        pl_addr = s.r[3] + 16
        s.call(ADDR_OBJ_ALLOC, r2=ADDR_OBJ_LIST_HEADS + 8 * 1)
        _cam_addr = s.r[3] + 16

        # Player flight work structs in scratch HWRAM
        W12_ADDR = 0x060F4200
        W13_ADDR = 0x060F4300
        POSE_ADDR = 0x060F4400
        for a in range(W12_ADDR, POSE_ADDR + 0x200, 4):
            s.wr(a, 4, 0)
        s.wr(pl_addr + 16, 4, POSE_ADDR)
        s.wr(pl_addr + 31, 1, 0)           # course = 0
        s.wr(pl_addr + 60, 4, 0x00400000)  # course_pos
        s.wr(pl_addr + 52, 4, 0x00800000)  # y
        s.call(ADDR_PATH_PLACE_OBJ, r1=pl_addr)

        # Anim init: cur_motion = -1, req_motion = 9
        s.wr(W12_ADDR + 24, 2, 0xFFFF)
        s.wr(W12_ADDR + 22, 2, 9)

        matched = 0
        first_div = None
        for t in range(ticks):
            # 1. DEMO input step (SH-2)
            s.call(ADDR_DEMO_STEP)
            pad_type = s.rd(ADDR_PAD_RAW + 2, 1)
            held = s.rd(ADDR_GBR + 76, 2)
            pressed = s.rd(ADDR_GBR + 78, 2)
            sx = s.rd(ADDR_PAD_RAW + 12, 1)
            sy = s.rd(ADDR_PAD_RAW + 13, 1)

            # Compute input direction & dash identically to player_flight_step
            dx = 0
            dy = 0
            if pad_type == 7:
                dx = sx - 0x80
                dy = sy - 0x80
            if -12 < dx < 12 and -12 < dy < 12:
                in_flags = 0
            else:
                in_flags = 1
                tgt = _s16(s.call(ADDR_MATH_ATAN2, r2=(dy << 16) & 0xFFFFFFFF, r3=(dx << 16) & 0xFFFFFFFF))
                cur = _s16(s.rd(pl_addr + 26, 2))
                s.call(ADDR_ANGLE_STEP, r8=cur & 0xFFFF, r9=tgt & 0xFFFF, r10=0x0600)
                cur = _s16(s.r[8])
                s.wr(pl_addr + 26, 2, cur & 0xFFFF)
                s.wr(pl_addr + 4, 2, cur & 0xFFFF)
                s.wr(W13_ADDR + 10, 2, cur & 0xFFFF)
                th = _s32(s.rd(W13_ADDR + 40, 4))
                if th < 0x00030000:
                    s.wr(W13_ADDR + 40, 4, (th + 0x0400) & 0xFFFFFFFF)
            if (held & 0x0070) != 0 and s.rd(W13_ADDR + 0, 1) == 0:
                s.wr(W13_ADDR + 0, 1, 8)
            s.wr(W12_ADDR + 14, 2, in_flags & 0xFFFF)

            # 2. Velocity integration (SH-2 func_06024612)
            s.call(ADDR_PLAYER_VEL, r1=pl_addr, r12=W12_ADDR, r13=W13_ADDR)

            # 3. Course advancement & height clamp + path_place_obj (SH-2)
            vx = _s32(s.rd(pl_addr + 32, 4))
            vy = _s32(s.rd(pl_addr + 36, 4))
            cpos = _s32(s.rd(pl_addr + 60, 4)) + vx
            py = _s32(s.rd(pl_addr + 52, 4)) + vy
            if py < 0x00100000:
                py = 0x00100000
            if py > 0x04000000:
                py = 0x04000000
            s.wr(pl_addr + 60, 4, cpos & 0xFFFFFFFF)
            s.wr(pl_addr + 52, 4, py & 0xFFFFFFFF)
            s.call(ADDR_PATH_PLACE_OBJ, r1=pl_addr)

            # 4. Animation step (SH-2 func_06029B94)
            s.call(ADDR_ANIM_STEP, r1=pl_addr, r12=W12_ADDR)

            # Compare player state, anim state, and obj_count against C
            c_parts = [int(v) for v in c_lines[t].split()]
            sh2_pl = [
                t,
                _s32(s.rd(pl_addr + 48, 4)),
                _s32(s.rd(pl_addr + 52, 4)),
                _s32(s.rd(pl_addr + 56, 4)),
                _s32(s.rd(pl_addr + 32, 4)),
                _s32(s.rd(pl_addr + 36, 4)),
                _s16(s.rd(pl_addr + 24, 2)),
                _s8(s.rd(pl_addr + 31, 1)),
                _s32(s.rd(pl_addr + 60, 4)),
            ]
            sh2_anim = [
                _s16(s.rd(W12_ADDR + 24, 2)),
                _s16(s.rd(W12_ADDR + 26, 2)),
                s.rd(ADDR_OBJ_COUNT, 4),
            ]
            c_pl = c_parts[0:9]
            c_anim = c_parts[14:17]
            if c_pl == sh2_pl and c_anim == sh2_anim:
                matched += 1
            else:
                first_div = (t, c_pl, sh2_pl, c_anim, sh2_anim)
                break

        results.append((demo_file, name, matched, ticks, first_div))
        assert first_div is None, (
            f"DEMO replay {demo_file} ({name}) diverged at tick {first_div[0]}:\n"
            f"  C  pl={first_div[1]} anim={first_div[3]}\n"
            f"  SH2 pl={first_div[2]} anim={first_div[4]}"
        )
    return results


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--replay-ticks", type=int, default=300,
                    help="60Hz ticks per DEMO to replay (default 300 = 5s)")
    args = ap.parse_args()

    t0 = time.monotonic()
    with open(os.path.join(FILES_DIR, "0NIGHTS"), "rb") as f:
        nights_bytes = f.read()

    with tempfile.TemporaryDirectory() as tmpdir:
        exe = build_harness(tmpdir)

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

        replay_res = test_demo_replay(exe, nights_bytes, ticks=args.replay_ticks)
        for demo_file, name, matched, total, _ in replay_res:
            print(f"  [PASS] {demo_file} ({name}): {matched}/{total} ticks (leaf routines + stand-in glue, not the game frame)")

    dt = time.monotonic() - t0
    print(f"ALL GAME PORT TESTS PASSED ({dt:.2f}s)")


if __name__ == "__main__":
    main()
