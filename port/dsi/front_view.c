#include <nds.h>
#include <string.h>

#include "front_view.h"
#include "platform/platform.h"
#include "sky.h"

enum { PICTURE = 3, BEHIND = 2, LAYER_3D = 0 };    /* the DS's backgrounds, as sky_init set them up */
#define PICTURE_VRAM ((uint16_t *)0x06000000)      /* bank B */
#define BEHIND_VRAM  ((uint16_t *)0x06020000)      /* bank D */

static int light;                        /* sixteenths towards white, or below 0 towards black */

/* For the check ROM's screenshots: see plat_set_capture_compose. */
static void compose_capture(uint16_t *pixels, const uint16_t *solid)
{
    (void)solid;
    for (unsigned i = 0; i < SCREEN_WIDTH * SCREEN_HEIGHT; i++) {
        uint16_t c = pixels[i];
        if (PICTURE_VRAM[i] & 0x8000)
            c = PICTURE_VRAM[i];
        else if (!(c & 0x8000))
            c = BG_PALETTE[BEHIND_VRAM[i / 2] >> (i & 1 ? 8 : 0) & 0xFF];
        unsigned much = (unsigned)(light < 0 ? -light : light), end = light < 0 ? 0 : 31 * much, out = 0x8000;
        for (unsigned shift = 0; shift < 15; shift += 5)
            out |= (((c >> shift & 31) * (16 - much) + end) / 16) << shift;
        pixels[i] = (uint16_t)out;
    }
}

void front_view_light(int offset)
{
    light = offset < 0 ? -((-offset + 8) / 16) : (offset + 8) / 16;
    REG_MASTER_BRIGHT = light < 0 ? 2 << 14 | -light : light ? 1 << 14 | light : 0;   /* 16 steps darker or lighter */
}

void front_view_open(void)
{
    front_view_light(-256);
    sky_show(false);
    dmaFillHalfWords(0, PICTURE_VRAM, SCREEN_WIDTH * SCREEN_HEIGHT * 2);
    dmaFillHalfWords(0, BEHIND_VRAM, SCREEN_WIDTH * SCREEN_HEIGHT);
    bgSetScroll(PICTURE, 0, 0);
    bgSetScroll(BEHIND, 0, 0);
    bgUpdate();
    bgSetPriority(PICTURE, 0);
    bgSetPriority(LAYER_3D, 1);
    bgSetPriority(BEHIND, 2);
    bgShow(PICTURE);
    bgShow(BEHIND);
    REG_BLDCNT = BLEND_NONE | BLEND_DST_BG2 | BLEND_DST_BACKDROP;
    glClearColor(0, 0, 0, 0);
    plat_set_capture_compose(compose_capture);
}

void front_view_close(void)
{
    front_view_light(-256);
    BG_PALETTE[0] = 0;
    bgHide(PICTURE);
    bgHide(BEHIND);
}

uint16_t *front_view_picture(void)
{
    return PICTURE_VRAM;
}

void front_view_behind(unsigned y, const uint8_t dots[256])
{
    uint16_t *to = BEHIND_VRAM + y * SCREEN_WIDTH / 2;
    for (unsigned x = 0; x < SCREEN_WIDTH; x += 2)
        *to++ = (uint16_t)(dots[x] | dots[x + 1] << 8);
}

void front_view_colour(uint8_t dot, uint16_t rgb555)
{
    BG_PALETTE[dot] = rgb555 & 0x7FFF;
}
