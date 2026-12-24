/* Live flight and recorded stage playback share the same terrain, sky,
 * character renderer and frame pacing. */
#include <nds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/asset.h"
#include "common/sky_scroll.h"
#include "common/stage.h"
#include "common/terrain.h"
#include "flight_view.h"
#include "frame.h"
#include "landtex.h"
#include "music.h"
#include "platform/platform.h"
#include "sky.h"
#include "vdp1_gx.h"
#include "view.h"

#define LIST0_BASE 0x060DC000u   /* the game's VDP1 list buffers (CMDLINK is relative) */
#define LIST1_BASE 0x060E2000u
#define LIST_BUDGET 758          /* GBR_VDP1_LEFT1 for a 0x6000-byte list */

#define LOADING_FRAMES 20        /* what the game takes to load each stage in sh2sys */
#define DEMO_TICKS 3600
#define MAX_PAIRS 4              /* catching up at most this many pairs a frame */

static uint8_t *vram;            /* image of VDP1 VRAM */
static uint8_t *grd_loaded;      /* the landscape as loaded */
static struct terrain_state state;
static struct terrain_out out;
static struct terrain_cam cam;
static struct stage_play play;
static struct stage_files files;
static struct sky_scroll sky_pos;
static struct sky_palette sky_pal;
static unsigned tick;            /* the stage tick about to run */
static unsigned paced_ticks, paced_frames;
static uint64_t us_ticks, us_terrain, us_draw, us_sky;   /* time spent, since the pacing reset */

/* Each paced picture: how long since the last, and where its time went. */
static struct landview_frame_rec frame_log[LANDVIEW_FRAME_LOG];
static struct landview_frame_rec worst[LANDVIEW_WORST];   /* the latest, past the first 8, most vblanks first */
static unsigned frame_n, frame_late, frame_late_vb;   /* pictures; late ones past the first 8 and their extra vblanks */
static uint64_t last_picture_us;
static uint32_t last_picture_vb;
static unsigned cur_pairs, cur_ticks_us, cur_music0, cur_skips0, cur_sky0, cur_fills0;

/* The bodies' and sprites' list (the game's list 0), kept from the last draw tick. */
#define MODEL_CMDS 1024
static struct vdp1_cmd model_cmds[MODEL_CMDS];
static int32_t model_next[MODEL_CMDS];
static struct vdp1_zsort_list model_zl;
static struct model_render_ctx model_ctx;
static struct player_draw_target body_draw;

static void begin_models(void)
{
    int budget = play.live.status ? MODEL_CMDS + 1 : LIST_BUDGET;
    vdp1_zsort_begin(&model_zl, model_cmds, model_next, MODEL_CMDS, budget, 0, 3);
}

static void *load(const char *name, uint32_t *size)
{
    size_t n = 0;
    void *p = asset_load(name, &n);
    *size = (uint32_t)n;
    return p;
}

/* landtex owns the landscape. Only the checks need recorded input. */
static bool load_stage(unsigned stage, bool live)
{
    char name[24];
    free((void *)files.prg);
    free((void *)files.demo);
    free((void *)files.rd_hdr);
    free((void *)files.rd);
    files.prg = files.demo = files.rd_hdr = files.rd = NULL;

    if (!files.nights)
        files.nights = load("0NIGHTS", &files.nights_size);
    if (!files.plmot)
        files.plmot = load("PLMOT.PRS", &files.plmot_size);
    if (!files.pcom)
        files.pcom = load("PCOM.PRS", &files.pcom_size);
    if (!files.pcomh)
        files.pcomh = load("PCOMH.PRS", &files.pcomh_size);
    if (!files.pltex)
        files.pltex = load("PLTEX.PRS", &files.pltex_size);
    files.vdp1_vram = vram;
    snprintf(name, sizeof name, "PRG%uP.PRS", stage / 2 + 1);
    files.prg = load(name, &files.prg_size);
    if (!live) {
        snprintf(name, sizeof name, "DEMO%02u.PRS", stage);
        files.demo = load(name, &files.demo_size);
    }
    snprintf(name, sizeof name, "RD%uP.PRS", stage / 2 + 1);
    files.rd = load(name, &files.rd_size);
    snprintf(name, sizeof name, "RD%uPH.PRS", stage / 2 + 1);
    files.rd_hdr = load(name, &files.rd_hdr_size);
    /* The stage code reads the land and, in Soft Museum, dents it where the
     * child bounces (terrain_rubber_step), so it gets the landscape itself. */
    files.grd = landtex_land()->grd;
    files.grd_mut = landtex_land()->grd;
    files.grd_size = (uint32_t)landtex_land()->grd_size;
    /* and a copy as loaded, for retries and demo loops */
    free(grd_loaded);
    grd_loaded = malloc(files.grd_size);
    if (grd_loaded) {
        memcpy(grd_loaded, files.grd, files.grd_size);
    }
    return files.nights && files.plmot && files.pcomh && files.pltex && files.prg && (live || files.demo) &&
           files.rd_hdr && files.rd && files.pcom && grd_loaded;
}

static bool restart_stage(bool live)
{
    /* The land as loaded and the terrain's state from the start: the stages
     * whose land moves (Alps, Forest, Soft Museum) change both as they play. */
    if (grd_loaded && files.grd_mut) {
        memcpy(files.grd_mut, grd_loaded, files.grd_size);
    }
    terrain_init(&state, state.stage, LIST0_BASE, LIST1_BASE, LIST_BUDGET);
    if (live) {
        if (!stage_start_live(&play, &files, state.stage))
            return false;
        flight_view_init(&play, &state);
    } else {
        stage_demo_init(&play, &files, state.stage, LOADING_FRAMES);
    }
    memset(&sky_pos, 0, sizeof sky_pos);
    memset(&sky_pal, 0, sizeof sky_pal);
    sky_cram_reset();
    tick = 0;
    stage_render_ctx(&play, &model_ctx);
    body_draw = (struct player_draw_target){
        .ctx = &model_ctx, .zl = &model_zl, .vram = vram, .vram_size = VDP1_VRAM_SIZE,
    };
    begin_models();
    play.draw = &body_draw;
    return true;
}

static void upload_sprites(unsigned first, unsigned last)
{
    for (unsigned id = first; id <= last && id <= play.tex.n_sprite; id++) {
        const struct tex_entry *e = &play.tex.sprite[id - 1];
        vdp1_gx_upload_texture(e->srca, e->size, 0x0008);
    }
}

static void upload_entry(const struct tex_entry *e)
{
    vdp1_gx_upload_texture(e->srca, e->size, 8);
}

bool landview_enter(bool live)
{
    struct land *l = landtex_land();
    unsigned stage = landtex_vdp2_stage(landtex_stage());
    if (!vram)
        vram = calloc(1, VDP1_VRAM_SIZE);
    if (!vram || !load_stage(stage, live)) {
        plat_log("Stage %02u: incomplete load\n", stage);
        return false;
    }
    land_load_vram(l, vram);
    state.stage = (uint8_t)stage;
    if (!restart_stage(live))
        return false;

    /* Every tile the stage's table names, in the mode terrain_init chose,
     * then the bodies' textures and their animation frames (4-bpp tables). */
    vdp1_gx_wait();
    vdp1_gx_upload_begin(&play.tex, live);
    vdp1_gx_upload_land(l, state.cmdsize, state.cmdpmod);
    unsigned land_used, dropped;
    vdp1_gx_tex_stats(&land_used, &dropped);
    /* Only these sets are drawn so far. Uploading the entire stage table
     * would exhaust texture banks A and C before reaching the items. */
    /* Live flight uses only NiGHTS. The recordings also draw the children. */
    for (unsigned i = 0; !live && i < play.tex.boot_models; i++)
        vdp1_gx_upload_texture(play.tex.model[i].srca, play.tex.model[i].size, 0x0008);
    for (unsigned i = 0; i < play.tex.boot_frames && i < TEX_FRAMES_MAX; i++)
        vdp1_gx_upload_texture(play.tex.frames[i], play.tex.frame_size[i], 0x0008);
    if (stage == 0)                         /* PRG1P 0x060B837A, 840C, 8464 */
        upload_sprites(0x181, 0x18A);
    if (stage == 6)                         /* PRG4P 0x060BBAD6, frames 0..7 */
        upload_sprites(0x218, 0x220);
    if (live)
        live_textures(&play, upload_entry);
    else
        object_textures(&play, upload_entry);
    vdp1_gx_upload_end();
    unsigned used;
    vdp1_gx_tex_stats(&used, &dropped);
    plat_log("tex KB: land %u, all %u, dropped %u\n", land_used >> 10, used >> 10, dropped);

    bool sky = sky_load(stage);
    vdp1_gx_upload_bank(sky_cram());
    sky_show(sky);
    glClearColor(0, 0, 0, sky ? 0 : 31);   /* transparent over the sky */
    return dropped == 0;
}

/* The console is the 32x24 tile layer on the lower screen. Leave it
 * alone between status changes so flight doesn't pay for text rendering. */
static void flight_guide(void)
{
    static const char *const names[] = {
        "Spring Valley", "Frozen Bell", "Mystic Forest",
        "Splash Garden", "Soft Museum", "Stick Canyon",
    };
    static unsigned last;
    unsigned key = (play.gs.stage << 24) | (play.live.status << 16) |
                   (play.mare << 8) | play.chips_needed | (play.live.acrobat_ticks ? 128 : 0);
    if (!play.live.status || (tick && last == key)) return;
    last = key;
    consoleClear();
    printf("\n  NiGHTS into Dreams...\n\n  %s\n  Mare %d / 4\n\n", names[play.gs.stage/2], play.mare + 1);
    const char *action = "Pause";
    if (play.live.status == LIVE_TIMEOUT || play.live.status == LIVE_CLEAR) {
        printf("  %s\n  Score %u\n  %u rings   %u enemies\n",
               play.live.status == LIVE_CLEAR ? "Stage clear!" : "Time up!",
               (unsigned)score_total(&play), play.live.rings, play.live.enemies);
        action = "Retry";
    } else if (play.live.status == LIVE_PAUSED) {
        printf("  Paused\n  Score %u\n  %u rings   %u enemies\n",
               (unsigned)score_total(&play), play.live.rings, play.live.enemies);
        action = "Resume";
    } else if (play.live.acrobat_ticks) {
        printf("  Acrobat time!\n  Tap L or R for tricks.\n\n");
    } else if (play.chips_needed > 0) {
        printf("  Bring blue chips to the\n  Ideya Capture.\n  %d more needed\n", (int)play.chips_needed);
    } else {
        printf("  Ideya freed!\n  Return to the palace.\n\n");
    }
    printf("\n  D-pad     Steer\n  A / B / Y Dash\n  L / R     Tricks\n\n"
           "  Start     %s\n  Select    Another dream\n\n"
           "  Loop around enemies or\n  dash through them to attack.\n", action);
}

void landview_music(void)
{
    /* the stages' sound files go by other names than their landscapes */
    static const char *const stems[LANDTEX_STAGES] = { "FORE", "ALPS", "MAG", "SEA", "RUBB", "SNOW" };
    music_play(stems[landtex_stage()]);
    flight_guide();
}

/* One tick of the stage; whether it was a tick that draws. */
static bool step(void)
{
    if (play.live.status > LIVE_FLYING) return false;
    if (!play.live.status && tick == DEMO_TICKS)
        restart_stage(false);
    bool draws = play.gs.draw_pass != 0;
    if (draws) {                      /* vdp1_cmdlist_begin: this tick draws */
        begin_models();
        body_draw.n_gouraud = 0;
        model_ctx.tick_count = play.gs.tick_count;
    }
    if (play.live.status)
        live_tick(&play);
    else
        stage_tick(&play);
    if (tick > 0) {     /* the game's sky starts a tick after the camera */
        sky_scroll_update(&sky_pos, &play.cam, state.stage, tick & 1, play.pl_obj->b.x,
                          play.gs.tick_count - 1);   /* as the tick saw it */
        sky_palette_update(&sky_pal, sky_cram(), state.stage, files.prg, files.prg_size,
                           play.gs.tick_count - 1, sky_pos.rbg0_y, play.pl_obj->b.x, play.pl_obj->b.z);
    }
    tick++;
    return draws;
}

/* The terrain as the camera now sees it: the game makes it on each tick that
 * draws (func_0600F212, on the slave SH-2), and the stages whose land moves
 * step it there, so it is made as often here. */
static void render_terrain(void)
{
    const struct obj_body *pl = &play.pl_obj->b;
    cam_fill_terrain_cam(&play.cam, &cam);
    cam.far_clip = play.far_clip;
    cam.player_x = pl->x;                   /* stage hooks read the player */
    cam.player_y = pl->y;
    cam.player_z = pl->z;
    terrain_render(&state, landtex_land(), &cam, &out);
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
        if (step())
            render_terrain();
}

static void draw_sky(void)
{
    sky_draw(&sky_pos);
}

/* Like the Saturn, the game runs at 60 ticks a second and is drawn every
 * other tick, after the tick that draws: here one pair of ticks per two of
 * the DS's vblanks (59.83 a second, the Saturn's 59.94). A frame that takes
 * longer runs the pairs it missed, so a picture is skipped, not time.
 * Returns false when no pair is due yet (the last picture stays up). */
static uint32_t pace_vb0, pace_pairs;   /* vblank count at the reset, pairs due and run since */

/* Every picture is shown two vblanks after its frame starts, not at the
 * first vblank after it is ready: a frame done before the vblank between
 * holds its list until then. Otherwise frames either side of 16.7 ms would
 * be shown one or three vblanks apart. */
static uint32_t frame_vb;               /* the vblank count its frame started at */
static bool picture_held;

static bool run_due_ticks(void)
{
    uint32_t due = (frame_vblanks() - pace_vb0) / 2;
    unsigned pairs = due - pace_pairs;
    if (!pairs)
        return false;
    if (pairs > MAX_PAIRS) {                /* too far behind: let time go */
        pace_pairs += pairs - MAX_PAIRS;
        pairs = MAX_PAIRS;
    }
    pace_pairs += pairs;
    frame_vb = frame_vblanks();
    struct music_stats ms;
    music_get_stats(&ms);
    cur_music0 = ms.render_total_us;
    cur_skips0 = ms.skips;
    sky_stats(&cur_sky0, &cur_fills0);
    cur_pairs = pairs;
    uint64_t t0 = plat_time_us();
    for (unsigned i = 0; i < pairs; i++) {
        step();
        step();
    }
    cur_ticks_us = (unsigned)(plat_time_us() - t0);
    us_ticks += cur_ticks_us;
    paced_ticks += pairs * 2;
    paced_frames++;
    return true;
}

const struct landview_frame_rec *landview_worst(void)
{
    return worst;
}

void landview_late(unsigned *pictures, unsigned *late, unsigned *late_vblanks)
{
    *pictures = frame_n > 8 ? frame_n - 8 : 0;
    *late = frame_late;
    *late_vblanks = frame_late_vb;
}

unsigned landview_frame_log(const struct landview_frame_rec **log)
{
    *log = frame_log;
    return frame_n < LANDVIEW_FRAME_LOG ? frame_n : LANDVIEW_FRAME_LOG;
}

void landview_pace_reset(void)
{
    if (picture_held) {
        vdp1_gx_send();
        picture_held = false;
    }
    pace_vb0 = frame_vblanks();
    pace_pairs = 0;
    last_picture_us = plat_time_us();
    last_picture_vb = pace_vb0;
    frame_n = frame_late = frame_late_vb = 0;
    memset(worst, 0, sizeof worst);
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
    if (picture_held && frame_vblanks() != frame_vb) {
        vdp1_gx_send();
        picture_held = false;
    }
    if (play.live.status) {
        if (play.live.status == LIVE_TIMEOUT || play.live.status == LIVE_CLEAR) {
            if (!(pressed & PAD_START)) return;
            if (!restart_stage(true)) {
                plat_log("Cannot restart stage.\n");
                return;
            }
            landview_pace_reset();
        } else if (pressed & PAD_START) {
            bool pause = play.live.status == LIVE_FLYING;
            play.live.status = pause ? LIVE_PAUSED : LIVE_FLYING;
            play.live.pending = 0;
            flight_guide();
            landview_pace_reset();
        }
        if (play.live.status == LIVE_PAUSED) return;
        live_input(&play, held, pressed);
    } else if (pressed & PAD_A) {
        restart_stage(false);
    }
    bool drew = true;
    if (st) {
        drew = step();                      /* the boot check: one tick a call */
    } else if (!run_due_ticks()) {
        return;
    }

    if (!st && play.live.status) flight_guide();
    uint64_t ts = plat_time_us();
    draw_sky();
    us_sky += plat_time_us() - ts;

    uint64_t t0 = plat_time_us();
    if (drew)                               /* else the last tick's terrain again */
        render_terrain();
    uint64_t t1 = plat_time_us();

    /* vdp1_cmdlist_end: far buckets first, each with the terrain's list (1)
     * before the bodies' (0). */
    vdp1_gx_begin();
    unsigned first = play.live.status ? flight_terrain_start(&out, model_zl.count) : 0;
    unsigned ti = first;
    for (int b = VDP1_ZSORT_BUCKETS - 1; b >= 0; b--) {
        while (ti < out.count && out.cmds[out.linked_order[ti]].z_bucket >= b)
            vdp1_gx_draw_terrain(&out.cmds[out.linked_order[ti++]]);
        for (int32_t m = model_zl.head[b]; m >= 0; m = model_zl.next[m])
            vdp1_gx_draw(&model_cmds[m], NULL);
    }
    while (ti < out.count)
        vdp1_gx_draw_terrain(&out.cmds[out.linked_order[ti++]]);
    unsigned polys = 0, verts = 0;
    unsigned drawn = 0;
    if (st) {
        drawn = vdp1_gx_end(&polys, &verts);
    } else {
        vdp1_gx_finish();
        if (frame_vblanks() != frame_vb)
            vdp1_gx_send();
        else
            picture_held = true;
    }
    uint64_t t2 = plat_time_us();
    us_terrain += t1 - t0;
    us_draw += t2 - t1;
    if (!st) {
        struct music_stats ms;
        music_get_stats(&ms);
        struct landview_frame_rec *r = &frame_log[frame_n++ % LANDVIEW_FRAME_LOG];
        r->tick = tick;
        r->interval_us = (unsigned)(t2 - last_picture_us);
        r->vblanks = frame_vblanks() - frame_vb;   /* 2 or more: the picture is late */
        if (frame_n > 8 && r->vblanks >= 2) {
            frame_late++;
            frame_late_vb += r->vblanks - 1;
        }
        last_picture_vb = frame_vb;
        r->pairs = cur_pairs;
        r->ticks_us = cur_ticks_us;
        r->terrain_us = (unsigned)(t1 - t0);
        r->draw_us = (unsigned)(t2 - t1);
        r->music_us = ms.render_total_us - cur_music0;
        r->skips = ms.skips - cur_skips0;
        unsigned sky_us, fills;
        sky_stats(&sky_us, &fills);
        r->sky_us = sky_us - cur_sky0;
        r->sky_fills = fills - cur_fills0;
        if (frame_n > 8 && (r->vblanks >= 2 || r->skips)) {
            unsigned k = LANDVIEW_WORST;
            while (k > 0 && worst[k - 1].vblanks + worst[k - 1].skips * 100 <= r->vblanks + r->skips * 100) {
                if (k < LANDVIEW_WORST)
                    worst[k] = worst[k - 1];
                k--;
            }
            if (k < LANDVIEW_WORST)
                worst[k] = *r;
        }
        last_picture_us = t2;
    }
    if (st) {
        st->commands = drawn;
        st->terrain_quads = out.count - first;
        st->missing = vdp1_gx_missing();
        st->ds_polygons = polys;
        st->ds_vertices = verts;
        st->render_us = (unsigned)(t1 - t0);
        st->draw_us = (unsigned)(t2 - t1);
    }
}
