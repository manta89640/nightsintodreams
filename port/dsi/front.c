#include <nds.h>
#include <stdlib.h>
#include <string.h>

#include "common/asset.h"
#include "common/be.h"
#include "common/front_shrink.h"
#include "common/title.h"
#include "frame.h"
#include "front.h"
#include "front_gx.h"
#include "front_view.h"
#include "hud.h"
#include "landtex.h"
#include "platform/platform.h"
#include "view.h"
#include "vdp1_gx.h"

#define PROGRAM_BASE 0x06004000u
#define TITLE_BASE   0x00200000u
#define PLTEX_BASE   0x00280000u
#define TITLE_SEED   0x06045668u         /* D_06045668 */
#define DEMO_ORDER   0x06046160u         /* D_06046160: six stage numbers */

enum { DEMOS = 6, PICTURE_VBLANKS = 2, SPARK_CMDS = 512 };

static uint8_t *program;                 /* 0NIGHTS, kept: every screen has its tables there */
static size_t program_size;
static uint8_t *title_file, *pltex_file, *vdp1, *vdp2;
static struct gmem mem;
static struct title title;
static uint32_t seed;
static unsigned demo;
static struct vdp1_cmd cmds[SPARK_CMDS];
static uint32_t shown_at;                /* the vblank the last picture was due at */

static bool load_program(void)
{
    if (program)
        return true;
    program = asset_load("0NIGHTS", &program_size);
    if (!program)
        return false;
    seed = be32(program + (TITLE_SEED - PROGRAM_BASE));
    demo = DEMOS - 1;
    return true;
}

static void add_file(uint8_t **file, const char *name, uint32_t base)
{
    size_t size = 0;
    *file = asset_load(name, &size);
    gmem_add(&mem, base, *file, (uint32_t)size);
}

/* The back screen's gradient: a colour a line, so a dot number a line. */
static void draw_behind(void)
{
    for (unsigned y = 0; y < SHRINK_H; y++) {
        uint8_t dots[SHRINK_W];
        front_view_colour((uint8_t)(y + 1), front_bg_back(&title.bg, y * SHRINK_LINES / SHRINK_H));
        memset(dots, (int)y + 1, sizeof dots);
        front_view_behind(y, dots);
    }
}

bool front_title_open(void)
{
    vdp1_gx_wait();
    front_view_open();
    hud_open(NULL);
    memset(&mem, 0, sizeof mem);
    if (!load_program())
        return false;
    gmem_add(&mem, PROGRAM_BASE, program, (uint32_t)program_size);
    add_file(&title_file, "TITLE.PRS", TITLE_BASE);
    add_file(&pltex_file, "PLTEX.PRS", PLTEX_BASE);
    vdp1 = calloc(1, 0x80000);
    vdp2 = malloc(FRONT_VRAM_SIZE);
    if (!title_file || !pltex_file || !vdp1 || !vdp2 || !title_start(&title, &mem, vdp2, vdp1, &seed)) {
        plat_log("Title: incomplete load\n");
        front_title_close();
        return false;
    }
    front_gx_open(vdp1, title.bg.cram);
    for (unsigned i = 0; i < TITLE_TEXTURES; i++) {
        uint16_t srca, size;
        if (title_texture(&title, i, &srca, &size))
            front_gx_texture(srca, size, 0x0888);
    }
    front_gx_close();
    draw_behind();
    front_shrink(title_line, &title, TITLE_W, 0, 0, SHRINK_W, SHRINK_H, front_view_picture());
    shown_at = frame_vblanks();
    return true;
}

void front_title_close(void)
{
    front_view_close();
    free(title_file);
    free(pltex_file);
    free(vdp1);
    free(vdp2);
    title_file = pltex_file = vdp1 = vdp2 = NULL;
}

/* Waits until the last picture has had its two vblanks, collecting the buttons newly
 * pressed. False if the console is being turned off. */
static bool wait_turn(uint32_t *pressed)
{
    *pressed = 0;
    do {
        if (!plat_frame_end())
            return false;
        *pressed |= plat_pad_pressed();
    } while (frame_vblanks() - shown_at < PICTURE_VBLANKS);
    shown_at = frame_vblanks();
    return true;
}

enum front_next front_title_frame(void)
{
    uint32_t pressed;
    if (!wait_turn(&pressed))
        return FRONT_OFF;
    front_view_light(title.fade.shown);
    for (unsigned i = 0; i < title.n_changes; i++) {
        const struct title_change *c = &title.changes[i];
        struct shrink_rect r = front_shrink_rect(TITLE_W, c->x, c->y, c->w, c->h);
        front_shrink(title_line, &title, TITLE_W, r.x0, r.y0, r.x1, r.y1, front_view_picture());
    }
    title.n_changes = 0;
    title_tick(&title, 0, false);
    title_tick(&title, front_pad(pressed), true);
    front_gx_draw(cmds, title_draw(&title, cmds, SPARK_CMDS));
    if (title.state != TITLE_DONE)
        return FRONT_STAYS;
    return title.demo_in <= 0 ? FRONT_TO_DEMO : FRONT_TO_SELECT;
}

unsigned front_next_demo(void)
{
    if (!load_program())
        return 0;
    const uint8_t *order = program + (DEMO_ORDER - PROGRAM_BASE);
    for (unsigned tries = 0; tries < DEMOS; tries++) {
        demo = (demo + 1) % DEMOS;
        for (unsigned land = 0; land < LANDTEX_STAGES; land++)
            if (landtex_vdp2_stage(land) == order[demo])
                return land;
    }
    return 0;
}

bool front_check(void)
{
    enum { LATE = 140 };
    if (!front_title_open())
        return false;
    uint32_t most = 0;
    for (unsigned i = 0; i < LATE; i++) {
        uint64_t before = plat_time_us();
        title_tick(&title, 0, false);
        title_tick(&title, 0, true);
        unsigned n = title_draw(&title, cmds, SPARK_CMDS), missing = front_gx_draw(cmds, n);
        uint32_t us = (uint32_t)(plat_time_us() - before);
        most = us > most ? us : most;
        if (missing) {
            plat_log("Title: %u of %u without texture\n", missing, n);
            return false;
        }
        plat_frame_end();
        front_view_light(title.fade.shown);
        if (i == 15 || i == LATE - 1)
            plat_capture_screen(i == 15 ? "title_fade" : "title");
    }
    uint64_t before = plat_time_us();
    front_shrink(title_line, &title, TITLE_W, 0, 0, SHRINK_W, SHRINK_H, front_view_picture());
    plat_log("Title: a picture %lu us at most,\nthe whole screen %lu us\n", (unsigned long)most,
             (unsigned long)(plat_time_us() - before));
    front_title_close();
    return true;
}
