/*
 * Landscape viewer: a stand-in player flies along the stage's course
 * (path_place_obj), the game's chase camera follows it (cam_update_chase),
 * the game's terrain renderer builds the VDP1 list (terrain_render), and
 * vdp1_gx draws it. Only the stand-in player isn't the game's code.
 */
#include <nds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/asset.h"
#include "common/camera.h"
#include "common/mtx.h"
#include "common/player.h"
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

static uint8_t *vram;            /* image of VDP1 VRAM */
static struct terrain_state state;
static struct terrain_out out;
static struct terrain_cam cam;
static struct cam_state chase;
static struct path_table course;
static uint8_t *prg;               /* PRGnP: the course tables */
static size_t prg_size;
static struct obj_node player;     /* stand-in: just a position on the course */

static void place_player(void)
{
    path_place_obj(&course, &player);          /* x, z and heading from course_pos */
}

static void follow(void)
{
    cam_update_chase(&chase, &player, player.b.y, NULL, &cam);
    cam.far_clip = 0x03000000;                 /* GBR_FAR_CLIP_OBJ at stage start */
    cam.player_x = player.b.x;                 /* stage hooks read the player */
    cam.player_y = player.b.y;
    cam.player_z = player.b.z;
}

static void settle_camera(void)
{
    cam_init(&chase, state.stage, 0);
    for (int i = 0; i < 120; i++)              /* let the camera swing in behind */
        follow();
}

static void start_course(unsigned stage)
{
    char name[24];
    free(prg);
    snprintf(name, sizeof name, "PRG%uP.PRS", stage / 2 + 1);
    prg = asset_load(name, &prg_size);
    course = (struct path_table){ prg, (uint32_t)prg_size, PRG_OVERLAY_BASE,
                                  path_stage_course_addr((uint8_t)stage), 0 };
    memset(&player, 0, sizeof player);
    player.b.course = 0;
    player.b.course_pos = 0x00400000;
    place_player();

    /* Stand-in for the game's start height (being ported): the height, in
     * steps of 64 units, at which the game's renderer shows the most terrain. */
    int32_t best_y = 0x02000000;
    unsigned best = 0;
    for (int32_t y = 0; y <= 0x06000000; y += 0x00400000) {
        player.b.y = y;
        settle_camera();
        terrain_render(&state, landtex_land(), &cam, &out);
        if (out.count > best) {
            best = out.count;
            best_y = y;
        }
    }
    player.b.y = best_y;
    settle_camera();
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

    start_course(stage);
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

/* Stand-in for the game's sky scroll: a full turn pans the layer's width. */
static void draw_sky(void)
{
    sky_draw((int)((uint16_t)chase.yaw * 512 >> 16), 400 - (chase.pitch >> 6));
}

void landview_frame(uint32_t held, uint32_t pressed, struct landview_stats *st)
{
    if (pressed & PAD_Z) {
        music_stop();                       /* loading takes longer than the music is rendered ahead */
        landtex_load(landtex_stage() + 1);
        enter_stage();
        landview_music();
    }
    if (held & PAD_RIGHT) player.b.course_pos += 0x00040000;
    if (held & PAD_LEFT)  player.b.course_pos -= 0x00040000;
    if (player.b.course_pos < 0)
        player.b.course_pos = 0;
    if (held & PAD_UP)    player.b.y += 4 << 16;
    if (held & PAD_DOWN)  player.b.y -= 4 << 16;
    place_player();
    follow();
    draw_sky();

    uint64_t t0 = plat_time_us();
    terrain_render(&state, landtex_land(), &cam, &out);
    uint64_t t1 = plat_time_us();

    vdp1_gx_begin();
    for (unsigned i = 0; i < out.count; i++) {
        const struct terrain_cmd *tc = &out.cmds[out.linked_order[i]];
        struct vdp1_cmd c = {
            .ctrl = tc->ctrl, .pmod = tc->pmod, .colr = tc->colr, .srca = tc->srca, .size = tc->size,
            .xa = tc->xa, .ya = tc->ya, .xb = tc->xb, .yb = tc->yb,
            .xc = tc->xc, .yc = tc->yc, .xd = tc->xd, .yd = tc->yd, .grda = tc->grda,
        };
        vdp1_gx_draw(&c, tc->gouraud);
    }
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
