/*
 * The stage's VDP2 background layers with the 3D layer. The Saturn shows
 * them at 352x224; here each is resampled to 256x192 into a bitmap
 * background, so the framing matches. A tiled DS background can't hold them:
 * an 8-bpp 512x1024 layer has far more than the 1024 distinct 8x8 tiles a DS
 * background can address. The decoded layers stay in main RAM.
 *
 * Which layers, in what order and how they mix comes from the game's own
 * registers as it leaves them after loading the stage (vdp2_layer_info): the
 * layer of the lowest priority is the back one; the highest, if the game adds
 * it to the picture (colour calculation in add mode), is the front one,
 * behind the 3D layer or, with a priority above the sprites', over it (Mystic
 * Forest's mist). The DS has two bitmap backgrounds beside the 3D layer;
 * Spring Valley has three such layers, of which the sky (NBG0) and the
 * mountains (RBG0) scroll as one (PRG1P 0x060B070C gives both the same
 * scroll), so they share the back one.
 *
 * The back layer is direct colour, in bank B (BG3). The front one is 8 bits
 * a dot in bank D (BG2) with its 256 colours in the DS's background palette:
 * every layer the game adds has one palette of 256, and the game changes its
 * colours as it plays (sky_palette_update), which here is 255 words. Adding
 * is the DS's alpha blending with both weights at 16.
 *
 * Each 256x256 bitmap is a wrapping ring: DS column u always shows layer
 * column u * 352/256 and row v layer row v * 224/192, so a scroll moves the
 * background in hardware and only the newly exposed columns and rows are
 * resampled.
 *
 * The rings change, and the scroll registers and the palette are written, by
 * a thread woken at each vblank: in the frame's blanking, together with the
 * 3D layer's buffer swap, so no column is seen at the wrong edge and the
 * layers never run a frame ahead of the 3D picture.
 */
#include <nds.h>
#include <stdalign.h>
#include <stdlib.h>
#include <string.h>

#include "common/be.h"
#include "platform/platform.h"
#include "common/vdp2.h"
#include "sky.h"
#include "tint.h"

#define SAT_W 352
#define SAT_H 224

struct ring {
    int bg;
    uint16_t *gfx;
    uint16_t *layer;          /* the decoded layer, RGB555, bit 15 opaque; or */
    uint8_t *dots;            /* its dots' own numbers, 0 transparent */
    unsigned w, h;
    bool drawn;
    int cur_x, cur_y;         /* the window's top left in layer pixels, not wrapped, */
    int cur_u, cur_v;         /* and in DS columns and rows */
};

static struct ring back = { .bg = -1 }, front = { .bg = -1 };
static enum vdp2_layer back_layer, front_layer;
static bool front_adds, front_over_3d;
static bool front_uses[256];         /* the colours its dots have */
static volatile bool front_dark;     /* and all of those are black now: adding it changes nothing */
static bool shown;
static uint16_t blending;            /* BLDCNT as the stage's layers need it */
static uint8_t dimmed;               /* the layers alone darkened, of 16 (sky_dim) */
static volatile bool front_out;      /* the front one left out meanwhile */

/* The colour RAM as the game has it (big-endian), from the stage as loaded;
 * the stage's overlay goes on writing it (sky_palette_update). */
static uint8_t cram[0x1000], cram_loaded[0x1000];
static unsigned front_pal;            /* the colour RAM entry of the front layer's colour 0 */
static uint8_t pal_applied[512];      /* that palette as the DS last got it */
static uint16_t pal_next[256];
static volatile bool pal_pending;

/* What sky_draw last asked for: each ring's window, in layer pixels. The
 * vblank thread takes it only once pending is set, after the whole target. */
static int target[2][2];
static volatile bool pending;
static volatile uint32_t busy_cycles, full_fills;   /* the vblank thread's time, whole redraws */
static Thread vblank_thread;
static alignas(8) uint8_t vblank_stack[1024];

static void compose_capture(uint16_t *pixels, const uint16_t *solid);
static int vblank_main(void *arg);

void sky_init(void)
{
    vramSetBankB(VRAM_B_MAIN_BG_0x06000000);
    vramSetBankD(VRAM_D_MAIN_BG_0x06020000);
    back.bg = bgInit(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0);
    front.bg = bgInit(2, BgType_Bmp8, BgSize_B8_256x256, 8, 0);   /* 0x06020000 */
    back.gfx = bgGetGfxPtr(back.bg);
    front.gfx = bgGetGfxPtr(front.bg);
    bgWrapOn(back.bg);
    bgWrapOn(front.bg);
    BG_PALETTE[0] = 0;        /* the back screen: black in every stage */
    plat_set_capture_compose(compose_capture);
    sky_show(false);
    tint_init();
    /* Above the game loop, below the music's thread. */
    threadPrepare(&vblank_thread, vblank_main, NULL, &vblank_stack[sizeof vblank_stack],
                  MAIN_THREAD_PRIO - 4);
    threadStart(&vblank_thread);
}

static void clear(struct ring *r)
{
    free(r->layer);
    free(r->dots);
    r->layer = NULL;
    r->dots = NULL;
    r->drawn = false;
}

/* The mask wrapping needs: a power of two a side. */
static bool wraps(const struct ring *r)
{
    return !(r->w & (r->w - 1)) && !(r->h & (r->h - 1));
}

uint8_t *sky_cram(void)
{
    return cram;
}

void sky_cram_reset(void)
{
    memcpy(cram, cram_loaded, sizeof cram);
}

bool sky_load(unsigned vdp2_stage)
{
    struct vdp2 v;
    pending = false;          /* the vblank thread leaves the rings alone */
    pal_pending = false;
    clear(&back);
    clear(&front);
    front_adds = front_over_3d = front_dark = false;
    if (!vdp2_load_snapshot(&v, vdp2_stage))
        return false;
    memcpy(cram_loaded, v.cram, sizeof cram_loaded);
    sky_cram_reset();

    /* The layers that are on, from the back: by priority, and of equals
     * NBG1 behind NBG0 behind RBG0. */
    static const enum vdp2_layer by_rank[3] = { VDP2_NBG1, VDP2_NBG0, VDP2_RBG0 };
    enum vdp2_layer order[3];
    struct vdp2_layer_info info[3];
    unsigned n = 0;
    for (unsigned pri = 1; pri <= 7; pri++)
        for (unsigned k = 0; k < 3; k++) {
            vdp2_layer_info(&v, by_rank[k], &info[by_rank[k]]);
            if (info[by_rank[k]].on && info[by_rank[k]].priority == pri)
                order[n++] = by_rank[k];
        }
    if (n == 0) {
        vdp2_free(&v);
        return false;
    }

    back_layer = order[0];
    back.layer = vdp2_layer_image(&v, back_layer, &back.w, &back.h);
    unsigned over = 1;
    if (n == 3 && vdp2_stage == 0 && order[0] == VDP2_NBG0 && order[1] == VDP2_RBG0 && back.layer) {
        /* Spring Valley: the mountains over the sky, in one layer. */
        unsigned w, h;
        uint16_t *top = vdp2_layer_image(&v, VDP2_RBG0, &w, &h);
        if (top && w == back.w && h == back.h)
            for (size_t i = 0; i < (size_t)w * h; i++)
                if (top[i] & 0x8000)
                    back.layer[i] = top[i];
        free(top);
        over = 2;
    }
    if (back.layer && !wraps(&back))
        clear(&back);

    if (over < n) {
        front_layer = order[n - 1];
        front.dots = vdp2_layer_dots(&v, front_layer, &front.w, &front.h, &front_pal);
        if (front.dots && !wraps(&front))
            clear(&front);
        if (front.dots) {
            front_adds = info[front_layer].adds;
            front_over_3d = info[front_layer].priority > vdp2_sprite_priority(&v);
            memset(front_uses, true, sizeof front_uses);
            memset(pal_applied, 0xFF, sizeof pal_applied);      /* no colour is 0xFFFF: all are sent */
        }
    }
    vdp2_free(&v);
    return back.layer != NULL;
}

/* An added dot that is black changes nothing on the Saturn. But the DS blends a see-through
 * 3D dot only with the layer right behind it, and would mix it with that black. So the dots
 * whose colour the stage never lights become clear ones: its overlay's animation is run
 * through once to find them, as if the player were in Mystic Forest's mist. */
void sky_clear_unlit(const uint8_t *prg, uint32_t prg_size, unsigned stage)
{
    static uint8_t trial[sizeof cram];
    bool lit[256] = { false };
    struct sky_palette pal = { 0 };
    if (!front.dots || !front_adds)
        return;
    memcpy(trial, cram_loaded, sizeof trial);
    for (unsigned tick = 0; tick < 1024; tick += 4) {
        sky_palette_update(&pal, trial, stage, prg, prg_size, tick, 0, 0x0D000000, 0);
        for (unsigned i = 1; i < 256; i++)
            lit[i] |= (be16(trial + (front_pal + i) * 2) & 0x7FFF) != 0;
    }
    memset(front_uses, 0, sizeof front_uses);
    for (size_t i = 0; i < (size_t)front.w * front.h; i++) {
        if (!lit[front.dots[i]])
            front.dots[i] = 0;
        front_uses[front.dots[i]] = true;
    }
}

static void show_front(void)
{
    if (shown && front.dots && !front_dark && !front_out)
        bgShow(front.bg);
    else
        bgHide(front.bg);
}

void sky_show(bool on)
{
    if (back.bg < 0)
        return;
    shown = on;
    plat_set_capture_compose(compose_capture);      /* the front end's screens have their own */
    if (on && back.layer)
        bgShow(back.bg);
    else
        bgHide(back.bg);
    show_front();
    /* The 3D layer in front of both, or between them. */
    bool over = on && front.dots && front_over_3d;
    bgSetPriority(back.bg, 3);
    bgSetPriority(front.bg, over ? 0 : 2);
    bgSetPriority(0, over ? 1 : 0);
    blending = on && front.dots && front_adds ? BLEND_ALPHA | BLEND_SRC_BG2 : BLEND_NONE;
    /* See-through dots of the 3D layer blend with the layer right behind them, a flash
     * (tint.c) with whatever is in front. */
    if (on) blending |= BLEND_DST_BG0 | BLEND_DST_BG2 | BLEND_DST_BG3 | BLEND_DST_BACKDROP;
    REG_BLDCNT = blending;
    REG_BLDALPHA = 16 | 16 << 8;
}

void sky_dim(unsigned sixteenths, bool flash)
{
    dimmed = (uint8_t)sixteenths;
    front_out = dimmed || flash;
    REG_BLDY = dimmed;
    REG_BLDCNT = dimmed ? (blending & 0xFF00) | BLEND_FADE_BLACK | BLEND_SRC_BG3 | BLEND_SRC_BACKDROP : blending;
    show_front();
}

static uint8_t ring_dots[256 * 256];      /* the front ring's dots, as in its VRAM */

/* Resample DS columns [u0, u1) of DS rows [v0, v1) into a ring. The layers
 * are 512 to 2048 pixels a side, so wrapping is a mask. */
static void fill(const struct ring *r, int u0, int u1, int v0, int v1)
{
    static uint16_t col_of[SCREEN_WIDTH];
    if (u1 <= u0 || v1 <= v0)
        return;
    for (int u = u0; u < u1; u++)
        col_of[u - u0] = (uint16_t)((int)((int64_t)u * SAT_W / SCREEN_WIDTH) & (int)(r->w - 1));
    for (int v = v0; v < v1; v++) {
        size_t line = (size_t)((int)((int64_t)v * SAT_H / SCREEN_HEIGHT) & (int)(r->h - 1)) * r->w;
        if (r->dots) {
            /* 8 bits a dot, two to a word: VRAM takes no byte writes, and
             * reading it back is slow, so the dots are kept here as well. */
            const uint8_t *src = r->dots + line;
            uint8_t *kept = ring_dots + (v & 255) * 256;
            uint16_t *row = r->gfx + (v & 255) * 128;
            for (int u = u0; u < u1; u++)
                kept[u & 255] = src[col_of[u - u0]];
            for (int u = u0 & ~1; u < u1; u += 2) {
                unsigned x = (unsigned)u & 255;
                row[x >> 1] = (uint16_t)(kept[x] | kept[x + 1] << 8);
            }
        } else {
            const uint16_t *src = r->layer + line;
            uint16_t *row = r->gfx + (v & 255) * 256;
            for (int u = u0; u < u1; u++)
                row[u & 255] = src[col_of[u - u0]];
        }
    }
}

/* Where x is on a layer that repeats every size pixels, the repeat nearest to near. */
static int nearest_repeat(int x, int near, unsigned size)
{
    int d = (x - near) & (int)(size - 1);
    return near + (d >= (int)size / 2 ? d - (int)size : d);
}

/* x, y: the Saturn window's top left in layer pixels. */
static void scroll(struct ring *r, int x, int y)
{
    if (!r->layer && !r->dots)
        return;
    /* A full turn of the camera ends 2048 pixels away on the same picture. The ring's
     * columns don't repeat there, and drawing it all again takes longer than a picture. */
    if (r->drawn) {
        x = nearest_repeat(x, r->cur_x, r->w);
        y = nearest_repeat(y, r->cur_y, r->h);
    }
    r->cur_x = x;
    r->cur_y = y;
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
    if (front.dots && !pal_pending && memcmp(pal_applied, cram + front_pal * 2, sizeof pal_applied)) {
        memcpy(pal_applied, cram + front_pal * 2, sizeof pal_applied);
        bool dark = front_adds;
        for (unsigned i = 1; i < 256; i++) {
            pal_next[i] = (uint16_t)(be16(pal_applied + i * 2) & 0x7FFF);
            if (pal_next[i] && front_uses[i])
                dark = false;
        }
        front_dark = dark;
        __sync_synchronize();
        pal_pending = true;
    }
    target[0][0] = pos[back_layer][0] >> 16;
    target[0][1] = pos[back_layer][1] >> 16;
    target[1][0] = pos[front_layer][0] >> 16;
    target[1][1] = pos[front_layer][1] >> 16;
    __sync_synchronize();
    pending = true;
}

static int vblank_main(void *arg)
{
    (void)arg;
    bool moved = false;         /* the rings are filled, but not yet scrolled there */
    for (;;) {
        threadWaitForVBlank();
        if (moved)
            bgUpdate();
        moved = false;
        tint_vblank();
        if (pal_pending) {
            for (unsigned i = 1; i < 256; i++)      /* 0 is the back screen's */
                BG_PALETTE[i] = pal_next[i];
            show_front();
            pal_pending = false;
        }
        if (!pending)
            continue;
        pending = false;
        uint32_t t0 = cpuGetTiming();
        scroll(&back, target[0][0], target[0][1]);
        scroll(&front, target[1][0], target[1][1]);
        /* Too late for this vblank: at the next, not halfway down the screen. */
        if (REG_VCOUNT >= SCREEN_HEIGHT)
            bgUpdate();
        else
            moved = true;
        busy_cycles += cpuGetTiming() - t0;
    }
    return 0;
}

void sky_stats(unsigned *us, unsigned *fills)
{
    *us = (unsigned)((uint64_t)busy_cycles * 1000000u / BUS_CLOCK);
    *fills = full_fills;
}

/* A ring's colour at a screen position: 0 where it shows nothing. */
static uint16_t ring_at(const struct ring *r, unsigned x, unsigned y)
{
    unsigned u = (unsigned)(r->cur_u + (int)x) & 255, v = (unsigned)(r->cur_v + (int)y) & 255;
    if (r->dots) {
        unsigned dot = ring_dots[v * 256 + u];
        return dot ? (uint16_t)(BG_PALETTE[dot] | 0x8000) : 0;
    }
    return r->layer ? r->gfx[v * 256 + u] : 0;
}

static uint16_t half_and_half(uint16_t a, uint16_t b)
{
    uint16_t out = 0x8000;
    for (int sh = 0; sh < 15; sh += 5)
        out |= (uint16_t)(((a >> sh & 31) + (b >> sh & 31)) / 2 << sh);
    return out;
}

static uint16_t dim(uint16_t c)
{
    uint16_t out = c & 0x8000;
    for (int sh = 0; sh < 15; sh += 5)
        out |= (uint16_t)((c >> sh & 31) * (16 - dimmed) / 16 << sh);
    return out;
}

/* The background layers with a 3D-only capture, as the DS's compositor
 * draws them (the capture can't include bank D's layer: it writes there).
 * Only the top two layers of a dot take part in its blending. */
static void compose_layers(uint16_t *pixels, const uint16_t *solid)
{
    if (!shown || (!back.layer && !front.dots))
        return;
    for (unsigned y = 0; y < SCREEN_HEIGHT; y++) {
        for (unsigned x = 0; x < SCREEN_WIDTH; x++) {
            uint16_t *p = &pixels[y * SCREEN_WIDTH + x];
            bool drew = *p & 0x8000;              /* the 3D layer, here */
            bool see_through = drew && !(solid[y * SCREEN_WIDTH + x] & 0x8000);
            if (drew && !see_through && !front_over_3d)
                continue;
            uint16_t b = dim(ring_at(&back, x, y)), f = front_dark || front_out ? 0 : ring_at(&front, x, y);
            uint16_t under = b & 0x8000 ? b : BG_PALETTE[0] | 0x8000;
            if (see_through && !(front_over_3d && f & 0x8000)) {
                *p = half_and_half(*p, f & 0x8000 ? f : under);
                continue;
            }
            uint16_t out = drew ? *p : under;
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

static void compose_capture(uint16_t *pixels, const uint16_t *solid)
{
    compose_layers(pixels, solid);
    tint_capture(pixels);
}
