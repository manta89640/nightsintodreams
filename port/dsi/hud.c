#include <nds.h>

#include "common/panel.h"
#include "common/stage.h"
#include "hud.h"
#include "platform/platform.h"

/* 256x192 dots of 8 bits: 48 KB, all of banks H and I. */
#define DOTS ((uint16_t *)0x06200000)

extern const uint8_t default_font_bin[];      /* libnds's: 256 cells of 8x8 */

static struct panel panel;
static bool open;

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

void hud_open(const struct stage_play *sp)
{
    static const struct panel_font font = { default_font_bin, 0, 256 };
    if (!open) {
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
    panel_init(&panel, sp, &font);
    swiWaitForVBlank();
    for (unsigned i = 0; i < 256; i++)
        BG_PALETTE_SUB[i] = panel.colours[i];
    send(&panel.changed[0]);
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
