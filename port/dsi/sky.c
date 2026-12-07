/*
 * The Saturn shows NBG0 at 352x224; here the same window is resampled to
 * 256x192 into a direct-colour bitmap background, so the framing matches. A
 * tiled DS background can't hold it: an 8-bpp 512x1024 layer has far more
 * than the 1024 distinct 8x8 tiles a DS background can address. The decoded
 * layer stays in main RAM (up to 1 MB) and only the visible window is copied.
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
static int last_x = -1, last_y = -1;

void sky_init(void)
{
    vramSetBankB(VRAM_B_MAIN_BG_0x06000000);
    bg = bgInit(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0);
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
    last_x = last_y = -1;
    if (!vdp2_load_snapshot(&v, vdp2_stage))
        return false;
    layer = vdp2_layer_image(&v, VDP2_NBG0, &layer_w, &layer_h);
    vdp2_free(&v);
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

void sky_draw(int x, int y)
{
    if (!layer || (x == last_x && y == last_y))
        return;
    last_x = x;
    last_y = y;

    static uint16_t col_of[SCREEN_WIDTH];
    for (int i = 0; i < SCREEN_WIDTH; i++)
        col_of[i] = (uint16_t)(((x + i * SAT_W / SCREEN_WIDTH) % (int)layer_w + (int)layer_w) % (int)layer_w);

    uint16_t *dst = bgGetGfxPtr(bg);
    for (int j = 0; j < SCREEN_HEIGHT; j++) {
        int row = ((y + j * SAT_H / SCREEN_HEIGHT) % (int)layer_h + (int)layer_h) % (int)layer_h;
        const uint16_t *src = layer + (size_t)row * layer_w;
        uint16_t *out = dst + j * 256;
        for (int i = 0; i < SCREEN_WIDTH; i += 2)   /* VRAM: no byte writes */
            *(uint32_t *)(out + i) = src[col_of[i]] | (uint32_t)src[col_of[i + 1]] << 16;
    }
}
