/*
 * The stage's VDP2 background layers with the 3D layer. The Saturn shows
 * them at 352x224; here each is resampled to 256x192 into a DS background,
 * so the framing matches. The decoded layers stay in main RAM.
 *
 * Which layers, in what order and how they mix comes from the game's own
 * registers as it leaves them after loading the stage (vdp2_layer_info): the
 * layer of the lowest priority is the back one; the highest, if the game adds
 * it to the picture (colour calculation in add mode), is the front one,
 * behind the 3D layer or, with a priority above the sprites', over it (Mystic
 * Forest's mist). Spring Valley has three such layers, of which the sky
 * (NBG0) and the mountains (RBG0) scroll as one (PRG1P 0x060B070C gives both
 * the same scroll), so they share the back one. Adding is the DS's alpha
 * blending with both weights at 16.
 *
 * Each layer is a 256x256 ring that wraps: DS column u always shows layer
 * column u * 352/256 and row v layer row v * 224/192, so a scroll moves the
 * background in hardware and only the newly exposed columns and rows are
 * resampled.
 *
 * Video memory. The textures take three of the four big banks (vdp1_gx.c)
 * and their colour tables bank E, which leaves the backgrounds bank B
 * (128 KB, at 0x06020000) and the two small ones, F and G (16 KB each):
 *
 *   - Without a front layer, the back ring is a direct-colour bitmap: all
 *     of B.
 *   - With one, if the back layer has no more than 256 colours (Mystic
 *     Forest, Stick Canyon) the back ring is an 8-bit bitmap in half of B,
 *     its colours in the DS's background palette. The front ring is 1024
 *     tiles of 8x8 dots in the other half, a tile a cell (its map in G at
 *     0x06000000), with its 256 colours in an extended palette (F).
 *   - With more (Spring Valley's 481), the back ring stays direct colour,
 *     and the front ring has what is left: F and G as 32 KB at 0x06000000,
 *     its map and 479 tiles, its colours in the background palette. Only
 *     cells that show something get a tile: of Spring Valley's rainbows and
 *     clouds no view has more than 421 such cells of its 825.
 *
 * The front layer is always one whose palette the game changes as it plays
 * (sky_palette_update), which here is 255 words.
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

#define SAT_W 352
#define SAT_H 224

enum ring_kind { RING_NONE, RING_DIRECT, RING_BITMAP, RING_TILES };

struct ring {
    enum ring_kind kind;
    int bg;
    uint16_t *gfx;            /* the bitmap, or the tiles */
    uint16_t *map;            /* RING_TILES: a tile number a cell, 32 by 32 */
    uint16_t *layer;          /* the decoded layer: RGB555, bit 15 opaque (RING_DIRECT); or */
    uint8_t *dots;            /* its dots' numbers */
    uint8_t *kept;            /* the ring's dots as they are in video memory, 256 by 256 */
    unsigned w, h;
    bool drawn;
    int cur_u, cur_v;         /* DS column and row at the window's top left */
};

static uint8_t kept_back[256 * 256], kept_front[256 * 256];
static struct ring back = { .bg = 3, .kept = kept_back }, front = { .bg = 2, .kept = kept_front };
static enum vdp2_layer back_layer, front_layer;
static bool front_adds, front_over_3d;
static bool shown;

/* The front ring's tiles when there are fewer than cells: tile 0 of them is
 * the empty one, and a cell has one of the others while it shows something. */
#define CELLS 1024
#define FEW_FIRST 32          /* the map lies where the first 32 would be */
#define FEW_TILES 480
static bool few;
static uint16_t cell_tile[CELLS];     /* 0: none */
static uint8_t cell_shown[CELLS];     /* its dots that show something */
static uint16_t free_tile[FEW_TILES];
static unsigned n_free;
static uint8_t shows[256];            /* whether a dot's number can ever show */
static unsigned cells_short;          /* cells left without a tile */

/* The colour RAM as the game has it (big-endian), from the stage as loaded;
 * the stage's overlay goes on writing it (sky_palette_update). */
static uint8_t cram[0x1000], cram_loaded[0x1000];
static unsigned front_pal;            /* the colour RAM entry of the front layer's colour 0 */
static uint8_t pal_applied[512];      /* that palette as the DS last got it */
static uint16_t pal_next[256];        /* the front ring's colours, as the DS has them */
static volatile bool pal_pending;
static uint16_t back_pal[256];        /* RING_BITMAP: the back ring's */

/* What sky_draw last asked for: each ring's window, in layer pixels. The
 * vblank thread takes it only once pending is set, after the whole target. */
static int target[2][2];
static volatile bool pending;
static volatile uint32_t busy_cycles, full_fills;   /* the vblank thread's time, whole redraws */
static Thread vblank_thread;
static alignas(8) uint8_t vblank_stack[1024];

static void compose_capture(uint16_t *pixels);
static int vblank_main(void *arg);

void sky_init(void)
{
    vramSetBankB(VRAM_B_MAIN_BG_0x06020000);
    BG_PALETTE[0] = 0;        /* the back screen: black in every stage */
    plat_set_capture_compose(compose_capture);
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
    r->kind = RING_NONE;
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

/* The back layer as dots of at most 256 colours, if it has no more: its
 * RGB image is freed. A dot that is clear shows the back screen, black. */
static bool to_bitmap(struct ring *r)
{
    static uint8_t number_of[32768];
    static uint8_t seen[32768 / 8];
    size_t n = (size_t)r->w * r->h;
    unsigned colours = 0;
    memset(seen, 0, sizeof seen);
    for (size_t i = 0; i < n; i++) {
        unsigned c = r->layer[i] & 0x8000 ? r->layer[i] & 0x7FFF : 0;
        if (!(seen[c >> 3] >> (c & 7) & 1)) {
            if (colours == 256)
                return false;
            seen[c >> 3] |= (uint8_t)(1u << (c & 7));
            number_of[c] = (uint8_t)colours;
            back_pal[colours++] = (uint16_t)c;
        }
    }
    uint8_t *dots = malloc(n);
    if (!dots)
        return false;
    for (size_t i = 0; i < n; i++)
        dots[i] = number_of[r->layer[i] & 0x8000 ? r->layer[i] & 0x7FFF : 0];
    free(r->layer);
    r->layer = NULL;
    r->dots = dots;
    return true;
}

bool sky_load(unsigned vdp2_stage, const uint8_t *prg, uint32_t prg_size)
{
    struct vdp2 v;
    pending = false;          /* the vblank thread leaves the rings alone */
    pal_pending = false;
    sky_show(false);
    clear(&back);
    clear(&front);
    front_adds = front_over_3d = false;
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
    if (!back.layer) {
        vdp2_free(&v);
        return false;
    }
    back.kind = RING_DIRECT;

    if (over < n) {
        front_layer = order[n - 1];
        front.dots = vdp2_layer_dots(&v, front_layer, &front.w, &front.h, &front_pal);
        if (front.dots && !wraps(&front))
            clear(&front);
    }
    if (front.dots) {
        front.kind = RING_TILES;
        front_adds = info[front_layer].adds;
        front_over_3d = info[front_layer].priority > vdp2_sprite_priority(&v);
        memset(pal_applied, 0xFF, sizeof pal_applied);      /* no colour is 0xFFFF: all are sent */
        /* A dot of an added layer shows nothing while it is black. */
        memset(shows, 1, sizeof shows);
        shows[0] = 0;
        if (front_adds)
            sky_palette_lit(shows, cram, front_pal, vdp2_stage, prg, prg_size);
        if (to_bitmap(&back))
            back.kind = RING_BITMAP;
    }
    vdp2_free(&v);

    /* The memory and the backgrounds for these two. */
    few = front.kind == RING_TILES && back.kind == RING_DIRECT;
    BG_PALETTE[0] = 0;
    if (back.kind == RING_BITMAP) {
        bgInit(back.bg, BgType_Bmp8, BgSize_B8_256x256, 8, 0);
        for (unsigned i = 0; i < 256; i++)
            BG_PALETTE[i] = back_pal[i];     /* its dots of colour 0 are clear, over a back screen of that colour */
        memset(back.kept, 0, 256 * 256);
    } else {
        bgInit(back.bg, BgType_Bmp16, BgSize_B16_256x256, 8, 0);
    }
    back.gfx = bgGetGfxPtr(back.bg);
    bgWrapOn(back.bg);
    if (front.kind == RING_TILES) {
        if (few) {
            vramSetBankF(VRAM_F_MAIN_BG_0x06000000);
            vramSetBankG(VRAM_G_MAIN_BG_0x06004000);
            REG_DISPCNT &= ~DISPLAY_BG_EXT_PALETTE;
            bgInit(front.bg, BgType_ExRotation, BgSize_ER_256x256, 0, 0);
        } else {
            vramSetBankG(VRAM_G_MAIN_BG_0x06000000);
            vramSetBankF(VRAM_F_BG_EXT_PALETTE_SLOT23);
            REG_DISPCNT |= DISPLAY_BG_EXT_PALETTE;
            bgInit(front.bg, BgType_ExRotation, BgSize_ER_256x256, 0, 12);    /* 0x06030000 */
        }
        front.gfx = bgGetGfxPtr(front.bg);
        front.map = bgGetMapPtr(front.bg);
        bgWrapOn(front.bg);
        memset(front.kept, 0, 256 * 256);
        memset(cell_tile, 0, sizeof cell_tile);
        memset(cell_shown, 0, sizeof cell_shown);
        cells_short = 0;
        if (few) {
            for (unsigned i = 0; i < 32; i++)
                front.gfx[FEW_FIRST * 32 + i] = 0;          /* the empty tile */
            for (unsigned c = 0; c < CELLS; c++)
                front.map[c] = FEW_FIRST;
            n_free = 0;
            for (unsigned t = FEW_TILES - 1; t >= 1; t--)
                free_tile[n_free++] = (uint16_t)(FEW_FIRST + t);
        } else {
            for (unsigned i = 0; i < CELLS * 32; i++)
                front.gfx[i] = 0;
            for (unsigned c = 0; c < CELLS; c++)
                front.map[c] = (uint16_t)c;
        }
    }
    sky_show(false);
    return true;
}

void sky_show(bool on)
{
    shown = on;
    if (on && back.kind)
        bgShow(back.bg);
    else
        bgHide(back.bg);
    if (on && front.kind)
        bgShow(front.bg);
    else
        bgHide(front.bg);
    /* The 3D layer in front of both, or between them. */
    bool over = on && front.kind && front_over_3d;
    bgSetPriority(back.bg, 3);
    bgSetPriority(front.bg, over ? 0 : 2);
    bgSetPriority(0, over ? 1 : 0);
    REG_BLDCNT = on && front.kind && front_adds
                 ? BLEND_ALPHA | BLEND_SRC_BG2 | BLEND_DST_BG3 | BLEND_DST_BACKDROP | (over ? BLEND_DST_BG0 : 0)
                 : BLEND_NONE;
    REG_BLDALPHA = 16 | 16 << 8;
}

/* A cell of the front ring gets a tile, with its dots as kept. */
static void cell_claim(struct ring *r, unsigned c)
{
    if (!n_free) {
        cells_short++;
        return;
    }
    unsigned t = free_tile[--n_free];
    const uint8_t *k = r->kept + (c >> 5) * 8 * 256 + (c & 31) * 8;
    uint16_t *w = r->gfx + t * 32;
    for (unsigned y = 0; y < 8; y++, k += 256)
        for (unsigned x = 0; x < 8; x += 2)
            *w++ = (uint16_t)(k[x] | k[x + 1] << 8);
    cell_tile[c] = (uint16_t)t;
    r->map[c] = (uint16_t)t;
}

/* A dot of the front ring, at (x, y) of its 256 by 256. */
static inline void tile_put(struct ring *r, unsigned x, unsigned y, unsigned dot)
{
    uint8_t *k = &r->kept[y * 256 + x];
    unsigned was = *k, c = (y >> 3) * 32 + (x >> 3), t = c;
    if (was == dot)
        return;
    *k = (uint8_t)dot;
    if (few) {
        cell_shown[c] = (uint8_t)(cell_shown[c] + shows[dot] - shows[was]);
        t = cell_tile[c];
        if (!cell_shown[c]) {
            if (t) {
                free_tile[n_free++] = (uint16_t)t;
                cell_tile[c] = 0;
                r->map[c] = FEW_FIRST;
            }
            return;
        }
        if (!t) {
            cell_claim(r, c);       /* writes this dot too */
            return;
        }
    }
    k = &r->kept[y * 256 + (x & ~1u)];
    r->gfx[t * 32 + (y & 7) * 4 + ((x & 7) >> 1)] = (uint16_t)(k[0] | k[1] << 8);
}

/* Resample DS columns [u0, u1) of DS rows [v0, v1) into a ring. The layers
 * are 512 to 2048 pixels a side, so wrapping is a mask. */
static void fill(struct ring *r, int u0, int u1, int v0, int v1)
{
    static uint16_t col_of[SCREEN_WIDTH];
    if (u1 <= u0 || v1 <= v0)
        return;
    for (int u = u0; u < u1; u++)
        col_of[u - u0] = (uint16_t)((int)((int64_t)u * SAT_W / SCREEN_WIDTH) & (int)(r->w - 1));
    for (int v = v0; v < v1; v++) {
        size_t line = (size_t)((int)((int64_t)v * SAT_H / SCREEN_HEIGHT) & (int)(r->h - 1)) * r->w;
        if (r->kind == RING_TILES) {
            const uint8_t *src = r->dots + line;
            for (int u = u0; u < u1; u++)
                tile_put(r, (unsigned)u & 255, (unsigned)v & 255, src[col_of[u - u0]]);
        } else if (r->kind == RING_BITMAP) {
            /* 8 bits a dot, two to a word: VRAM takes no byte writes, and
             * reading it back is slow, so the dots are kept here as well. */
            const uint8_t *src = r->dots + line;
            uint8_t *kept = r->kept + (v & 255) * 256;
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

static void scroll(struct ring *r, int x, int y)
{
    if (!r->kind)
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
    if (front.kind && !pal_pending && memcmp(pal_applied, cram + front_pal * 2, sizeof pal_applied)) {
        memcpy(pal_applied, cram + front_pal * 2, sizeof pal_applied);
        for (unsigned i = 1; i < 256; i++)
            pal_next[i] = (uint16_t)(be16(pal_applied + i * 2) & 0x7FFF);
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
    for (;;) {
        threadWaitForVBlank();
        if (pal_pending) {
            /* The front ring's colours: the background palette's, or with an
             * 8-bit back ring there, its own (extended palette slot 2). */
            uint16_t *pal = BG_PALETTE;
            if (!few) {
                vramSetBankF(VRAM_F_LCD);
                pal = VRAM_F;
            }
            for (unsigned i = 1; i < 256; i++)      /* 0 is clear */
                pal[i] = pal_next[i];
            if (!few)
                vramSetBankF(VRAM_F_BG_EXT_PALETTE_SLOT23);
            pal_pending = false;
        }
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

unsigned sky_cells_short(void)
{
    return cells_short;
}

/* A ring's colour at a screen position: 0 where it shows nothing. */
static uint16_t ring_at(const struct ring *r, unsigned x, unsigned y)
{
    unsigned u = (unsigned)(r->cur_u + (int)x) & 255, v = (unsigned)(r->cur_v + (int)y) & 255;
    if (r->kind == RING_DIRECT)
        return r->gfx[v * 256 + u];
    if (r->kind == RING_BITMAP)
        return (uint16_t)(back_pal[r->kept[v * 256 + u]] | 0x8000);
    if (r->kind == RING_TILES) {
        unsigned dot = r->kept[v * 256 + u];
        if (few && !cell_tile[(v >> 3) * 32 + (u >> 3)])
            return 0;
        return dot ? (uint16_t)(pal_next[dot] | 0x8000) : 0;
    }
    return 0;
}

/* The background layers with a 3D-only capture, as the DS's compositor
 * draws them (the capture writes over a bank a background is in). */
static void compose_capture(uint16_t *pixels)
{
    if (!shown || !back.kind)
        return;
    for (unsigned y = 0; y < SCREEN_HEIGHT; y++) {
        for (unsigned x = 0; x < SCREEN_WIDTH; x++) {
            uint16_t *p = &pixels[y * SCREEN_WIDTH + x];
            bool solid = *p & 0x8000;             /* the 3D layer drew here */
            if (solid && !front_over_3d)
                continue;
            uint16_t b = ring_at(&back, x, y), f = ring_at(&front, x, y);
            uint16_t out = solid ? *p : b & 0x8000 ? b : 0x8000;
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
