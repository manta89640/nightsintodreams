/*
 * The stage's VDP2 background layers behind the 3D layer. The Saturn shows
 * them at 352x224; here each is resampled to 256x192 into a direct-colour
 * bitmap background, so the framing matches. A tiled DS background can't
 * hold them: an 8-bpp 512x1024 layer has far more than the 1024 distinct 8x8
 * tiles a DS background can address. The decoded layers stay in main RAM.
 *
 * Each 256x256 bitmap is a wrapping ring: DS column u always shows layer
 * column u * 352/256 and row v layer row v * 224/192, so a scroll moves the
 * background in hardware and only the newly exposed columns and rows are
 * resampled.
 *
 * The rings change, and the scroll registers are written, by a thread woken
 * at each vblank: in the frame's blanking, together with the 3D layer's
 * buffer swap, so no column is seen at the wrong edge and the layers never
 * run a frame ahead of the 3D picture.
 *
 * Two layers at most: the back one in bank B (BG3), the front one in bank D
 * (BG2), drawn over it either plainly, its colour 0 transparent where the
 * layer's transparency is on, or added to it, which the DS's alpha blending
 * does with both weights at 16 (VDP2 colour calculation in add mode).
 */
#include <nds.h>
#include <stdalign.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform.h"
#include "common/vdp2.h"
#include "sky.h"

#define SAT_W 352
#define SAT_H 224
#define RING_BYTES (256 * 256 * 2)

struct ring {
    int bg;
    uint16_t *gfx;
    uint16_t *layer;          /* the decoded layer, RGB555, bit 15 opaque */
    unsigned w, h;
    bool drawn;
    int cur_u, cur_v;         /* DS column and row at the window's top left */
};

static struct ring back = { .bg = -1 }, front = { .bg = -1 };

/* What sky_draw last asked for: each ring's window, in layer pixels. The
 * vblank thread takes it only once pending is set, after the whole target. */
static int target[2][2];
static volatile bool pending;
static volatile uint32_t busy_cycles, full_fills;   /* the vblank thread's time, whole redraws */
static Thread vblank_thread;
static alignas(8) uint8_t vblank_stack[1024];
static bool front_adds;
static bool shown;

/* Which layers each normal stage shows, back to front, and how (the stage's
 * PRINA/PRIR priorities and CCCTL; Alps' NBG1 rainbows have no room). */
static const struct {
    enum vdp2_layer back, front;
    bool has_front, adds;
} stage_layers[6] = {
    { VDP2_NBG0, VDP2_RBG0, true, false },   /* Alps: the mountains and lake over the sky */
    { VDP2_NBG0, VDP2_NBG0, false, false },  /* Snow */
    { VDP2_NBG0, VDP2_NBG1, true, true },    /* Forest: the canopy added */
    { VDP2_NBG0, VDP2_NBG0, false, false },  /* Ocean */
    { VDP2_NBG0, VDP2_NBG0, false, false },  /* Rubber */
    { VDP2_RBG0, VDP2_NBG0, true, true },    /* Magnet: the storm added over the clouds */
};
static unsigned stage_index;

static void compose_capture(uint16_t *pixels);
static int vblank_main(void *arg);

void sky_init(void)
{
    vramSetBankB(VRAM_B_MAIN_BG_0x06000000);
    vramSetBankD(VRAM_D_MAIN_BG_0x06020000);
    back.bg = bgInit(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0);
    front.bg = bgInit(2, BgType_Bmp16, BgSize_B16_256x256, 8, 0);   /* 0x06020000 */
    back.gfx = bgGetGfxPtr(back.bg);
    front.gfx = bgGetGfxPtr(front.bg);
    bgWrapOn(back.bg);
    bgWrapOn(front.bg);
    bgSetPriority(back.bg, 3);
    bgSetPriority(front.bg, 2);
    bgSetPriority(0, 0);      /* the 3D layer in front */
    BG_PALETTE[0] = 0;        /* the back screen: black in every stage */
    plat_set_capture_compose(compose_capture);
    sky_show(false);
    /* Above the game loop, below the music's thread. */
    threadPrepare(&vblank_thread, vblank_main, NULL, &vblank_stack[sizeof vblank_stack],
                  MAIN_THREAD_PRIO - 4);
    threadStart(&vblank_thread);
}

static bool decode(struct ring *r, const struct vdp2 *v, enum vdp2_layer layer)
{
    r->layer = vdp2_layer_image(v, layer, &r->w, &r->h);
    r->drawn = false;
    if (r->layer && ((r->w & (r->w - 1)) || (r->h & (r->h - 1)))) {
        free(r->layer);       /* fill() wraps with masks */
        r->layer = NULL;
    }
    return r->layer != NULL;
}

static void clear(struct ring *r)
{
    free(r->layer);
    r->layer = NULL;
    r->drawn = false;
}

bool sky_load(unsigned vdp2_stage)
{
    struct vdp2 v;
    pending = false;          /* the vblank thread leaves the rings alone */
    stage_index = (vdp2_stage >> 1) % 6;
    clear(&back);
    clear(&front);
    if (!vdp2_load_snapshot(&v, vdp2_stage))
        return false;
    bool ok = decode(&back, &v, stage_layers[stage_index].back);
    if (stage_layers[stage_index].has_front)
        decode(&front, &v, stage_layers[stage_index].front);
    front_adds = stage_layers[stage_index].adds;
    vdp2_free(&v);
    return ok;
}

void sky_show(bool on)
{
    if (back.bg < 0)
        return;
    shown = on;
    if (on && back.layer)
        bgShow(back.bg);
    else
        bgHide(back.bg);
    if (on && front.layer)
        bgShow(front.bg);
    else
        bgHide(front.bg);
    /* The 3D layer blends by its own alpha over what is under it (far land
     * fading out); the front layer, in Forest and Magnet, adds to the back. */
    REG_BLDCNT = BLEND_ALPHA | BLEND_SRC_BG0 | (on && front.layer && front_adds ? BLEND_SRC_BG2 : 0) |
                 BLEND_DST_BG2 | BLEND_DST_BG3 | BLEND_DST_BACKDROP;
    REG_BLDALPHA = 16 | 16 << 8;
}

/* Resample DS columns [u0, u1) of DS rows [v0, v1) into a ring. The layers
 * are 512 or 1024 pixels a side, so wrapping is a mask. */
static void fill(const struct ring *r, int u0, int u1, int v0, int v1)
{
    static uint16_t col_of[SCREEN_WIDTH];
    if (u1 <= u0 || v1 <= v0)
        return;
    for (int u = u0; u < u1; u++)
        col_of[u - u0] = (uint16_t)((int)((int64_t)u * SAT_W / SCREEN_WIDTH) & (int)(r->w - 1));
    for (int v = v0; v < v1; v++) {
        const uint16_t *src = r->layer + (size_t)((int)((int64_t)v * SAT_H / SCREEN_HEIGHT) & (int)(r->h - 1)) * r->w;
        uint16_t *row = r->gfx + (v & 255) * 256;
        for (int u = u0; u < u1; u++)    /* 16-bit writes: VRAM takes no byte writes */
            row[u & 255] = src[col_of[u - u0]];
    }
}

static void scroll(struct ring *r, int x, int y)
{
    if (!r->layer)
        return;
    /* x, y: the Saturn window's top left in layer pixels. */
    int u = (int)((int64_t)x * SCREEN_WIDTH / SAT_W), v = (int)((int64_t)y * SCREEN_HEIGHT / SAT_H);
    int du = u - r->cur_u, dv = v - r->cur_v;
    if (!r->drawn || du <= -SCREEN_WIDTH || du >= SCREEN_WIDTH || dv <= -SCREEN_HEIGHT || dv >= SCREEN_HEIGHT) {
        full_fills++;
        fill(r, u, u + SCREEN_WIDTH, v, v + SCREEN_HEIGHT);
    } else {
        /* Rows the window moved onto, whole; then the new columns of the rest. */
        int keep0 = dv > 0 ? v : r->cur_v, keep1 = dv > 0 ? r->cur_v + SCREEN_HEIGHT : v + SCREEN_HEIGHT;
        if (dv > 0)
            fill(r, u, u + SCREEN_WIDTH, r->cur_v + SCREEN_HEIGHT, v + SCREEN_HEIGHT);
        else if (dv < 0)
            fill(r, u, u + SCREEN_WIDTH, v, r->cur_v);
        if (du > 0)
            fill(r, r->cur_u + SCREEN_WIDTH, u + SCREEN_WIDTH, keep0, keep1);
        else if (du < 0)
            fill(r, u, r->cur_u, keep0, keep1);
    }
    r->drawn = true;
    r->cur_u = u;
    r->cur_v = v;
    bgSetScroll(r->bg, u & 255, v & 255);
}

void sky_draw(const struct sky_scroll *s)
{
    int32_t pos[3][2] = {
        { s->nbg0_x, s->nbg0_y }, { s->nbg1_x, s->nbg1_y }, { s->rbg0_x, s->rbg0_y },
    };
    enum vdp2_layer b = stage_layers[stage_index].back, f = stage_layers[stage_index].front;
    target[0][0] = pos[b][0] >> 16;
    target[0][1] = pos[b][1] >> 16;
    target[1][0] = pos[f][0] >> 16;
    target[1][1] = pos[f][1] >> 16;
    __sync_synchronize();
    pending = true;
}

static int vblank_main(void *arg)
{
    (void)arg;
    for (;;) {
        threadWaitForVBlank();
        if (!pending)
            continue;
        pending = false;
        uint32_t t0 = cpuGetTiming();
        scroll(&back, target[0][0], target[0][1]);
        scroll(&front, target[1][0], target[1][1]);
        bgUpdate();
        busy_cycles += cpuGetTiming() - t0;
    }
    return 0;
}

void sky_stats(unsigned *us, unsigned *fills)
{
    *us = (unsigned)((uint64_t)busy_cycles * 1000000u / BUS_CLOCK);
    *fills = full_fills;
}

static uint16_t ring_at(const struct ring *r, unsigned x, unsigned y)
{
    if (!r->layer)
        return 0;
    return r->gfx[((r->cur_v + (int)y) & 255) * 256 + ((r->cur_u + (int)x) & 255)];
}

/* The background layers under a 3D-only capture, as the DS's compositor
 * draws them (the capture can't include bank D's layer: it writes there). */
static void compose_capture(uint16_t *pixels)
{
    if (!shown || (!back.layer && !front.layer))
        return;
    for (unsigned y = 0; y < SCREEN_HEIGHT; y++) {
        for (unsigned x = 0; x < SCREEN_WIDTH; x++) {
            uint16_t *p = &pixels[y * SCREEN_WIDTH + x];
            if (*p & 0x8000)
                continue;             /* the 3D layer drew here */
            uint16_t b = ring_at(&back, x, y), f = ring_at(&front, x, y);
            uint16_t out = b & 0x8000 ? b : BG_PALETTE[0] | 0x8000;
            if (f & 0x8000) {
                if (front_adds) {
                    uint16_t sum = 0;
                    for (int sh = 0; sh < 15; sh += 5) {
                        unsigned c = (out >> sh & 31) + (f >> sh & 31);
                        sum |= (uint16_t)((c > 31 ? 31 : c) << sh);
                    }
                    out = sum | 0x8000;
                } else {
                    out = f;
                }
            }
            *p = out;
        }
    }
}
