/*
 * Landscape viewer: the stage's attract demo, run by the port's game code
 * (stage_demo_init, stage_demo_tick: exact to the game for its first 362
 * ticks, see docs/game.md), seen through the game's camera, with the
 * landscape built by the game's terrain renderer and drawn by vdp1_gx.
 */
#include <nds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/asset.h"
#include "common/sky_scroll.h"
#include "common/stage.h"
#include "common/terrain.h"
#include "landtex.h"
#include "music.h"
#include "platform/platform.h"
#include "sky.h"
#include "vdp1_gx.h"
#include "view.h"

#define LIST0_BASE 0x060DC000u   /* the game's VDP1 list buffers (CMDLINK is relative) */
#define LIST1_BASE 0x060E2000u
#define LIST_BUDGET 758          /* GBR_VDP1_LEFT1 for a 0x6000-byte list */

/* The DSi draws further than the Saturn: the far clip times VIEW_SCALE, the
 * terrain's command budget raised to match (in the game's order the budget
 * runs out mid-grid, not at the far end), and the bodies' fog stretched with
 * the terrain's, which follows the far clip. The game's own far clip, which
 * its logic reads, is untouched. */
#define VIEW_SCALE(v) ((v) * 3 / 2)
#define TERRAIN_BUDGET (TERRAIN_MAX_QUADS + 1)
#define LOADING_FRAMES 20        /* what the game takes to load each stage in sh2sys */
#define DEMO_TICKS 3600
#define TICK_US 16683            /* one game tick: a Saturn NTSC field */
#define MAX_PAIRS 4              /* catching up at most this many pairs a frame */

static uint8_t *vram;            /* image of VDP1 VRAM */
static struct terrain_state state;
static struct terrain_out out;
static struct terrain_cam cam;
static struct stage_play play;
static struct stage_files files;
static struct sky_scroll sky_pos;
static unsigned tick;            /* the demo tick about to run */
static uint64_t clock_us;        /* real time the game has been run up to */
static unsigned paced_ticks, paced_frames;
static uint64_t us_ticks, us_terrain, us_draw, us_sky;   /* time spent, since the pacing reset */

/* The bodies' list (the game's list 0), kept from the last draw tick. */
#define MODEL_CMDS 1024
static struct vdp1_cmd model_cmds[MODEL_CMDS];
static int32_t model_next[MODEL_CMDS];
static struct vdp1_zsort_list model_zl;
static struct model_render_ctx model_ctx;
static struct player_draw_target body_draw;

static void *load(const char *name, uint32_t *size)
{
    size_t n = 0;
    void *p = asset_load(name, &n);
    *size = (uint32_t)n;
    return p;
}

/* The demo's files; the landscape (GRD) is landtex's. */
static bool load_demo(unsigned stage)
{
    char name[24];
    free((void *)files.prg);
    free((void *)files.demo);
    free((void *)files.rd_hdr);
    files.prg = files.demo = files.rd_hdr = NULL;

    if (!files.nights)
        files.nights = load("0NIGHTS", &files.nights_size);
    if (!files.plmot)
        files.plmot = load("PLMOT.PRS", &files.plmot_size);
    if (!files.pcomh)
        files.pcomh = load("PCOMH.PRS", &files.pcomh_size);
    if (!files.pltex)
        files.pltex = load("PLTEX.PRS", &files.pltex_size);
    files.vdp1_vram = vram;
    snprintf(name, sizeof name, "PRG%uP.PRS", stage / 2 + 1);
    files.prg = load(name, &files.prg_size);
    snprintf(name, sizeof name, "DEMO%02u.PRS", stage);
    files.demo = load(name, &files.demo_size);
    snprintf(name, sizeof name, "RD%uPH.PRS", stage / 2 + 1);
    files.rd_hdr = load(name, &files.rd_hdr_size);
    files.grd = landtex_land()->grd;
    files.grd_size = (uint32_t)landtex_land()->grd_size;
    return files.nights && files.plmot && files.pcomh && files.pltex && files.prg && files.demo &&
           files.rd_hdr;
}

static void restart_demo(void)
{
    stage_demo_init(&play, &files, state.stage, LOADING_FRAMES);
    memset(&sky_pos, 0, sizeof sky_pos);
    tick = 0;
    model_ctx = (struct model_render_ctx){
        .focal = 0x100, .far_clip = VIEW_SCALE(play.far_clip), .far_clip_obj = VIEW_SCALE(play.far_clip),
        .fog_near = (int16_t)VIEW_SCALE(play.fog_near), .fog_scale = (int16_t)(play.fog_scale * 2 / 3),
        .fog_r = play.fog_r, .fog_g = play.fog_g, .fog_b = play.fog_b, .stage = state.stage,
        .model_tex_table = play.tex.model, .model_tex_count = play.tex.n_model,
    };
    body_draw = (struct player_draw_target){
        .ctx = &model_ctx, .zl = &model_zl, .vram = vram, .vram_size = VDP1_VRAM_SIZE,
    };
    vdp1_zsort_begin(&model_zl, model_cmds, model_next, MODEL_CMDS, LIST_BUDGET, 0, 3);
    play.draw = &body_draw;
}

static void enter_stage(void)
{
    struct land *l = landtex_land();
    unsigned stage = landtex_vdp2_stage(landtex_stage());
    if (!vram)
        vram = calloc(1, VDP1_VRAM_SIZE);
    land_load_vram(l, vram);
    terrain_init(&state, (uint8_t)stage, LIST0_BASE, LIST1_BASE, TERRAIN_BUDGET);

    /* The demo first: setting it up loads the bodies' textures into vram. */
    if (!load_demo(stage))
        plat_log("Demo %02u: files missing\n", stage);
    restart_demo();

    /* Every tile the stage's table names, in the mode terrain_init chose,
     * then the bodies' textures and their animation frames (4-bpp tables). */
    vdp1_gx_upload_begin(vram);
    for (unsigned i = 0; i < l->n_entries; i++) {
        const uint8_t *e = l->grd + 16 + i * 4;
        vdp1_gx_upload_texture((uint16_t)(e[2] << 8 | e[3]), state.cmdsize, state.cmdpmod);
    }
    unsigned land_used, dropped;
    vdp1_gx_tex_stats(&land_used, &dropped);
    for (unsigned i = 0; i < play.tex.n_model; i++)
        vdp1_gx_upload_texture(play.tex.model[i].srca, play.tex.model[i].size, 0x0008);
    for (unsigned i = 0; i < play.tex.n_frames && i < TEX_FRAMES_MAX; i++)
        vdp1_gx_upload_texture(play.tex.frames[i], play.tex.frame_size[i], 0x0008);
    vdp1_gx_upload_end();
    unsigned used;
    vdp1_gx_tex_stats(&used, &dropped);
    plat_log("tex KB: land %u, all %u, dropped %u\n", land_used >> 10, used >> 10, dropped);

    bool sky = sky_load(stage);
    sky_show(sky);
    glClearColor(0, 0, 0, sky ? 0 : 31);   /* transparent over the sky */
}

void landview_enter(void)
{
    enter_stage();
}

void landview_music(void)
{
    /* the stages' sound files go by other names than their landscapes */
    static const char *const stems[LANDTEX_STAGES] = { "FORE", "ALPS", "MAG", "SEA", "RUBB", "SNOW" };
    music_play(stems[landtex_stage()]);
}

static void step(void)
{
    if (tick == DEMO_TICKS)
        restart_demo();
    if (play.gs.draw_pass) {          /* vdp1_cmdlist_begin: this tick draws */
        vdp1_zsort_begin(&model_zl, model_cmds, model_next, MODEL_CMDS, LIST_BUDGET, 0, 3);
        body_draw.n_gouraud = 0;
        model_ctx.tick_count = play.gs.tick_count;
    }
    stage_demo_tick(&play);
    if (tick > 0)       /* the game's sky starts a tick after the camera */
        sky_scroll_update(&sky_pos, &play.cam, state.stage, tick & 1, play.pl_obj->b.x,
                          play.gs.tick_count - 1);   /* as the tick saw it */
    tick++;
}

uint32_t terrain_clock(void)
{
    return cpuGetTiming();
}

extern uint32_t terrain_prof[TERRAIN_PROF_PHASES];
extern uint32_t terrain_prof_verts, terrain_prof_quads, terrain_prof_patches;

void landview_profile(struct landview_profile *p)
{
    enum { RUNS = 4 };
    memset(terrain_prof, 0, sizeof terrain_prof);
    terrain_prof_verts = terrain_prof_quads = terrain_prof_patches = 0;
    uint32_t t0 = cpuGetTiming();
    for (int r = 0; r < RUNS; r++)
        terrain_render(&state, landtex_land(), &cam, &out);
    uint32_t t1 = cpuGetTiming();
    for (int r = 0; r < RUNS; r++) {
        vdp1_gx_begin();
        for (unsigned i = 0; i < out.count; i++)
            vdp1_gx_draw_terrain(&out.cmds[out.linked_order[i]]);
    }
    uint32_t t2 = cpuGetTiming();
    unsigned n = 0;
    for (int r = 0; r < RUNS; r++) {
        vdp1_gx_begin();
        for (int b = VDP1_ZSORT_BUCKETS - 1; b >= 0; b--)
            for (int32_t m = model_zl.head[b]; m >= 0; m = model_zl.next[m]) {
                vdp1_gx_draw(&model_cmds[m], NULL);
                n++;
            }
    }
    uint32_t t3 = cpuGetTiming();
    vdp1_gx_begin();                   /* the next frame starts a fresh list */
    p->quads = out.count;
    p->model_cmds = n / RUNS;
    p->terrain_render = (t1 - t0) / RUNS;
    for (int i = 0; i < TERRAIN_PROF_PHASES; i++)
        p->phase[i] = terrain_prof[i] / RUNS;
    p->verts = terrain_prof_verts / RUNS;
    p->cand_quads = terrain_prof_quads / RUNS;
    p->patches = terrain_prof_patches / RUNS;
    p->terrain_convert = (t2 - t1) / RUNS;
    p->model_convert = (t3 - t2) / RUNS;
}

void landview_advance(unsigned ticks)
{
    while (ticks--)
        step();
}

static void draw_sky(void)
{
    sky_draw(&sky_pos);
}

/* Like the Saturn, the game runs at 60 ticks a second and is drawn every
 * other tick, after the tick that draws. Real time decides how many pairs of
 * ticks run: when a frame takes longer, the next ones skip pictures, not time.
 * Returns false when no pair is due yet (the last picture stays up). */
static bool run_due_ticks(void)
{
    uint64_t now = plat_time_us();
    unsigned pairs = (unsigned)((now - clock_us) / (2 * TICK_US));
    if (!pairs)
        return false;
    if (pairs > MAX_PAIRS) {                /* too far behind: let time go */
        clock_us = now - 2 * TICK_US * MAX_PAIRS;
        pairs = MAX_PAIRS;
    }
    clock_us += (uint64_t)pairs * 2 * TICK_US;
    uint64_t t0 = plat_time_us();
    for (unsigned i = 0; i < pairs; i++) {
        step();
        step();
    }
    us_ticks += plat_time_us() - t0;
    paced_ticks += pairs * 2;
    paced_frames++;
    return true;
}

void landview_pace_reset(void)
{
    clock_us = plat_time_us();
    paced_ticks = paced_frames = 0;
    us_ticks = us_terrain = us_draw = us_sky = 0;
}

void landview_pace_stats(unsigned *ticks, unsigned *frames)
{
    *ticks = paced_ticks;
    *frames = paced_frames;
}

void landview_pace_times(unsigned *ticks_ms, unsigned *terrain_ms, unsigned *draw_ms,
                         unsigned *sky_ms)
{
    *sky_ms = (unsigned)(us_sky / 1000);
    *ticks_ms = (unsigned)(us_ticks / 1000);
    *terrain_ms = (unsigned)(us_terrain / 1000);
    *draw_ms = (unsigned)(us_draw / 1000);
}

void landview_frame(uint32_t held, uint32_t pressed, struct landview_stats *st)
{
    (void)held;
    if (pressed & PAD_Z) {
        music_stop();                       /* loading takes longer than the music is rendered ahead */
        landtex_load(landtex_stage() + 1);
        enter_stage();
        landview_music();
        landview_pace_reset();
    }
    if (pressed & PAD_A)
        restart_demo();
    if (st) {
        step();                             /* the boot check: one tick a call */
    } else if (!run_due_ticks()) {
        return;
    }

    const struct obj_body *pl = &play.pl_obj->b;
    cam_fill_terrain_cam(&play.cam, &cam);
    cam.far_clip = VIEW_SCALE(play.far_clip);
    cam.player_x = pl->x;                   /* stage hooks read the player */
    cam.player_y = pl->y;
    cam.player_z = pl->z;
    uint64_t ts = plat_time_us();
    draw_sky();
    us_sky += plat_time_us() - ts;

    uint64_t t0 = plat_time_us();
    terrain_render(&state, landtex_land(), &cam, &out);
    uint64_t t1 = plat_time_us();

    /* vdp1_cmdlist_end: far buckets first, each with the terrain's list (1)
     * before the bodies' (0). */
    vdp1_gx_begin();
    unsigned ti = 0;
    for (int b = VDP1_ZSORT_BUCKETS - 1; b >= 0; b--) {
        while (ti < out.count && out.cmds[out.linked_order[ti]].z_bucket >= b)
            vdp1_gx_draw_terrain(&out.cmds[out.linked_order[ti++]]);
        for (int32_t m = model_zl.head[b]; m >= 0; m = model_zl.next[m])
            vdp1_gx_draw(&model_cmds[m], NULL);
    }
    while (ti < out.count)
        vdp1_gx_draw_terrain(&out.cmds[out.linked_order[ti++]]);
    unsigned polys = 0, verts = 0;
    unsigned drawn = st ? vdp1_gx_end(&polys, &verts) : vdp1_gx_end(NULL, NULL);
    uint64_t t2 = plat_time_us();
    us_terrain += t1 - t0;
    us_draw += t2 - t1;
    if (st) {
        st->commands = drawn;
        st->missing = vdp1_gx_missing();
        st->ds_polygons = polys;
        st->ds_vertices = verts;
        st->render_us = (unsigned)(t1 - t0);
        st->draw_us = (unsigned)(t2 - t1);
    }
}
