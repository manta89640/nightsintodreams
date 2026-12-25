#include <nds.h>
#include <stdlib.h>

#include "common/asset.h"
#include "common/panel.h"
#include "common/stage.h"
#include "hud.h"
#include "platform/platform.h"

/* 256x192 dots of 8 bits: 48 KB, all of banks H and I. */
#define DOTS ((uint16_t *)0x06200000)

static struct panel panel;
static struct panel_art art;                   /* kept: every dream's is in it */
static bool open, scores;

/* VRAM takes no byte writes; the parts start and end at even columns. */
static void send(const struct panel_rect *r)
{
    for (int y = r->y; y < r->y + r->h; y++) {
        const uint8_t *src = &panel.dots[y][r->x];
        uint16_t *dst = DOTS + (y * PANEL_W + r->x) / 2;
        for (int x = 0; x < r->w; x += 2)
            *dst++ = (uint16_t)(src[x] | src[x + 1] << 8);
    }
}

static void load_art(void)
{
    static const char *const names[5] = { "0NIGHTS", "PLTEX.PRS", "SELECTH.PRS", "SELECT.PRS", "SELECT_S.PRS" };
    struct panel_file f[5] = { { NULL, 0 } };
    for (unsigned i = 0; i < 5; i++)
        f[i].p = asset_load(names[i], &f[i].size);
    struct panel_files files = { .nights = f[0], .pltex = f[1], .selecth = f[2], .select = f[3], .select_s = f[4] };
    if (!panel_art_read(&art, &files))
        plat_log("Lower screen: art not read\n");
    for (unsigned i = 0; i < 5; i++)
        free((void *)f[i].p);
}

static void open_screen(void)
{
    if (open)
        return;
    load_art();
    /* The log is still kept for tools/dsi_run.py; its text goes nowhere. */
    static uint16_t nowhere[32 * 32];
    PrintConsole *log = consoleSelect(consoleGetDefault());
    consoleSelect(log);
    log->fontBgMap = nowhere;
    videoSetModeSub(MODE_5_2D);
    vramSetBankH(VRAM_H_SUB_BG);
    vramSetBankI(VRAM_I_SUB_BG_0x06208000);
    bgInitSub(3, BgType_Bmp8, BgSize_B8_256x256, 0, 0);
    open = true;
}

static void send_all(void)
{
    swiWaitForVBlank();
    for (unsigned i = 0; i < 256; i++)
        BG_PALETTE_SUB[i] = panel.colours[i];
    send(&panel.changed[0]);
}

void hud_open(const struct stage_play *sp)
{
    open_screen();
    scores = false;
    panel_init(&panel, sp, &art);
    send_all();
}

void hud_scores(const struct gmem *mem, const struct score_view *v, enum score_page page)
{
    open_screen();
    if (!scores)
        panel_scores_init(&panel, &art);
    scores = true;
    panel_scores(&panel, mem, v, page);
    send_all();
}

void hud_draw(const struct stage_play *sp)
{
    panel_draw(&panel, sp);
    for (unsigned i = 0; i < panel.n_changed; i++)
        send(&panel.changed[i]);
    panel_twinkle(&panel.colours[PANEL_STAR], sp->gs.tick_count);
    for (unsigned i = 0; i < PANEL_TWINKLES; i++)
        BG_PALETTE_SUB[PANEL_STAR + i] = panel.colours[PANEL_STAR + i];
}

void hud_capture(const char *label)
{
    uint16_t *shot = plat_new_shot(label);
    for (unsigned i = 0; shot && i < PANEL_W * PANEL_H; i++)
        shot[i] = BG_PALETTE_SUB[DOTS[i / 2] >> (i & 1 ? 8 : 0) & 255] | 0x8000;
    if (shot)
        plat_shot_done();
}
