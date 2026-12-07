/*
 * The Saturn shows NBG0 at 352x224; here the same window is resampled to
 * 256x192 into a direct-colour bitmap background, so the framing matches. A
 * tiled DS background can't hold it: an 8-bpp 512x1024 layer has far more
 * than the 1024 distinct 8x8 tiles a DS background can address. The decoded
 * layer stays in main RAM (up to 1 MB).
 *
 * The 256x256 bitmap is a wrapping ring: DS column u always shows layer
 * column u * 352/256 and row v layer row v * 224/192, so a scroll moves the
 * background in hardware and only the newly exposed columns and rows are
 * resampled.
 */
#include <nds.h>
#include <stdlib.h>

#include "common/vdp2.h"
#include "sky.h"

#define SAT_W 352
#define SAT_H 224

static int bg = -1;
static uint16_t *layer;
static unsigned layer_w, layer_h;
static bool drawn;
static int cur_u, cur_v;          /* DS column and row at the window's top left */

void sky_init(void)
{
    vramSetBankB(VRAM_B_MAIN_BG_0x06000000);
    bg = bgInit(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0);
    bgWrapOn(bg);
    bgSetPriority(bg, 3);
    bgSetPriority(0, 0);      /* the 3D layer in front */
    BG_PALETTE[0] = 0;        /* backdrop where the sky is transparent */
    sky_show(false);
}

bool sky_load(unsigned vdp2_stage)
{
    struct vdp2 v;
    free(layer);
    layer = NULL;
    drawn = false;
    if (!vdp2_load_snapshot(&v, vdp2_stage))
        return false;
    layer = vdp2_layer_image(&v, VDP2_NBG0, &layer_w, &layer_h);
    vdp2_free(&v);
    if (layer && ((layer_w & (layer_w - 1)) || (layer_h & (layer_h - 1)))) {
        free(layer);          /* fill() wraps with masks */
        layer = NULL;
    }
    return layer != NULL;
}

void sky_show(bool on)
{
    if (bg < 0)
        return;
    if (on && layer)
        bgShow(bg);
    else
        bgHide(bg);
}

/* Resample DS columns [u0, u1) of DS rows [v0, v1) into the ring. The
 * layers are 512 or 1024 pixels a side, so wrapping is a mask. */
static void fill(int u0, int u1, int v0, int v1)
{
    static uint16_t col_of[SCREEN_WIDTH];
    if (u1 <= u0 || v1 <= v0)
        return;
    for (int u = u0; u < u1; u++)
        col_of[u - u0] = (uint16_t)((int)((int64_t)u * SAT_W / SCREEN_WIDTH) & (int)(layer_w - 1));
    uint16_t *dst = bgGetGfxPtr(bg);
    for (int v = v0; v < v1; v++) {
        const uint16_t *src = layer + (size_t)((int)((int64_t)v * SAT_H / SCREEN_HEIGHT) & (int)(layer_h - 1)) * layer_w;
        uint16_t *row = dst + (v & 255) * 256;
        for (int u = u0; u < u1; u++)    /* 16-bit writes: VRAM takes no byte writes */
            row[u & 255] = src[col_of[u - u0]];
    }
}

void sky_draw(int x, int y)
{
    if (!layer)
        return;
    /* x, y: the Saturn window's top left in layer pixels. */
    int u = (int)((int64_t)x * SCREEN_WIDTH / SAT_W), v = (int)((int64_t)y * SCREEN_HEIGHT / SAT_H);
    int du = u - cur_u, dv = v - cur_v;
    if (!drawn || du <= -SCREEN_WIDTH || du >= SCREEN_WIDTH || dv <= -SCREEN_HEIGHT || dv >= SCREEN_HEIGHT) {
        fill(u, u + SCREEN_WIDTH, v, v + SCREEN_HEIGHT);
    } else {
        /* Rows the window moved onto, whole; then the new columns of the rest. */
        int keep0 = dv > 0 ? v : cur_v, keep1 = dv > 0 ? cur_v + SCREEN_HEIGHT : v + SCREEN_HEIGHT;
        if (dv > 0)
            fill(u, u + SCREEN_WIDTH, cur_v + SCREEN_HEIGHT, v + SCREEN_HEIGHT);
        else if (dv < 0)
            fill(u, u + SCREEN_WIDTH, v, cur_v);
        if (du > 0)
            fill(cur_u + SCREEN_WIDTH, u + SCREEN_WIDTH, keep0, keep1);
        else if (du < 0)
            fill(u, cur_u, keep0, keep1);
    }
    drawn = true;
    cur_u = u;
    cur_v = v;
    bgSetScroll(bg, u & 255, v & 255);
    bgUpdate();
}
