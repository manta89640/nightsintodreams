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
#define FAR_CLIP 0x03000000      /* GBR_FAR_CLIP_OBJ */
#define LOADING_FRAMES 20        /* what the game takes to load each stage in sh2sys */
#define DEMO_TICKS 3600

static uint8_t *vram;            /* image of VDP1 VRAM */
static struct terrain_state state;
static struct terrain_out out;
static struct terrain_cam cam;
static struct stage_play play;
static struct stage_files files;
static unsigned tick;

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
    snprintf(name, sizeof name, "PRG%uP.PRS", stage / 2 + 1);
    files.prg = load(name, &files.prg_size);
    snprintf(name, sizeof name, "DEMO%02u.PRS", stage);
    files.demo = load(name, &files.demo_size);
    snprintf(name, sizeof name, "RD%uPH.PRS", stage / 2 + 1);
    files.rd_hdr = load(name, &files.rd_hdr_size);
    files.grd = landtex_land()->grd;
    files.grd_size = (uint32_t)landtex_land()->grd_size;
    return files.nights && files.plmot && files.pcomh && files.prg && files.demo && files.rd_hdr;
}

static void restart_demo(void)
{
    stage_demo_init(&play, &files, state.stage, LOADING_FRAMES);
    tick = 0;
    model_ctx = (struct model_render_ctx){
        .focal = 0x100, .far_clip = FAR_CLIP, .far_clip_obj = FAR_CLIP,
        .fog_near = 0x140, .fog_scale = 0x555, .stage = state.stage,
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
    terrain_init(&state, (uint8_t)stage, LIST0_BASE, LIST1_BASE, LIST_BUDGET);

    /* Every tile the stage's table names, in the mode terrain_init chose. */
    vdp1_gx_upload_begin(vram);
    for (unsigned i = 0; i < l->n_entries; i++) {
        const uint8_t *e = l->grd + 16 + i * 4;
        vdp1_gx_upload_texture((uint16_t)(e[2] << 8 | e[3]), state.cmdsize, state.cmdpmod);
    }
    vdp1_gx_upload_end();

    if (!load_demo(stage))
        plat_log("Demo %02u: files missing\n", stage);
    restart_demo();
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
    if (++tick > DEMO_TICKS)
        restart_demo();
    if (play.gs.draw_pass) {          /* vdp1_cmdlist_begin: this tick draws */
        vdp1_zsort_begin(&model_zl, model_cmds, model_next, MODEL_CMDS, LIST_BUDGET, 0, 3);
        body_draw.n_gouraud = 0;
        model_ctx.tick_count = play.gs.tick_count;
    }
    stage_demo_tick(&play);
}

static void draw_terrain_cmd(const struct terrain_cmd *tc)
{
    struct vdp1_cmd c = {
        .ctrl = tc->ctrl, .pmod = tc->pmod, .colr = tc->colr, .srca = tc->srca, .size = tc->size,
        .xa = tc->xa, .ya = tc->ya, .xb = tc->xb, .yb = tc->yb,
        .xc = tc->xc, .yc = tc->yc, .xd = tc->xd, .yd = tc->yd, .grda = tc->grda,
    };
    vdp1_gx_draw(&c, tc->gouraud);
}

void landview_advance(unsigned ticks)
{
    while (ticks--)
        step();
}

/* Stand-in for the game's sky scroll: a full turn pans the layer's width. */
static void draw_sky(void)
{
    sky_draw((int)((uint16_t)play.cam.yaw * 512 >> 16), 400 - (play.cam.pitch >> 6));
}

void landview_frame(uint32_t held, uint32_t pressed, struct landview_stats *st)
{
    (void)held;
    if (pressed & PAD_Z) {
        music_stop();                       /* loading takes longer than the music is rendered ahead */
        landtex_load(landtex_stage() + 1);
        enter_stage();
        landview_music();
    }
    if (pressed & PAD_A)
        restart_demo();
    step();

    const struct obj_body *pl = &play.pl_obj->b;
    cam_fill_terrain_cam(&play.cam, &cam);
    cam.far_clip = FAR_CLIP;
    cam.player_x = pl->x;                   /* stage hooks read the player */
    cam.player_y = pl->y;
    cam.player_z = pl->z;
    draw_sky();

    uint64_t t0 = plat_time_us();
    terrain_render(&state, landtex_land(), &cam, &out);
    uint64_t t1 = plat_time_us();

    /* vdp1_cmdlist_end: far buckets first, each with the terrain's list (1)
     * before the bodies' (0). */
    vdp1_gx_begin();
    unsigned ti = 0;
    for (int b = VDP1_ZSORT_BUCKETS - 1; b >= 0; b--) {
        while (ti < out.count && out.cmds[out.linked_order[ti]].z_bucket >= b)
            draw_terrain_cmd(&out.cmds[out.linked_order[ti++]]);
        for (int32_t m = model_zl.head[b]; m >= 0; m = model_zl.next[m])
            vdp1_gx_draw(&model_cmds[m], NULL);
    }
    while (ti < out.count)
        draw_terrain_cmd(&out.cmds[out.linked_order[ti++]]);
    unsigned drawn = vdp1_gx_end();
    while (GFX_STATUS & BIT(27))     /* geometry engine busy */
        ;
    uint64_t t2 = plat_time_us();
    if (st) {
        st->commands = drawn;
        st->missing = vdp1_gx_missing();
        st->ds_polygons = GFX_POLYGON_RAM_USAGE;
        st->ds_vertices = GFX_VERTEX_RAM_USAGE;
        st->render_us = (unsigned)(t1 - t0);
        st->draw_us = (unsigned)(t2 - t1);
    }
    glFlush(0);
}
