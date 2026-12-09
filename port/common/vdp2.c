#include "vdp2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asset.h"
#include "be.h"
#include "platform/platform.h"

#define SNAP_REGS  0x10
#define SNAP_CRAM  0x90
#define SNAP_VRAM  0x1090
#define SNAP_LIVE  (SNAP_VRAM + 0x80000)
#define SNAP_SIZE  (SNAP_LIVE + 0x120)
#define VRAM_SIZE  0x80000u

/* VDP2 registers, by their offsets in the chip */
#define BGON   0x20
#define CHCTLA 0x28
#define CHCTLB 0x2A
#define PNCN0  0x30
#define PNCR   0x38
#define PLSZ   0x3A
#define MPOFN  0x3C
#define MPOFR  0x3E
#define MPABN0 0x40
#define MPABRA 0x50
#define SPCTL  0xE0
#define CCCTL  0xEC
#define PRISA  0xF0
#define PRINA  0xF8
#define PRIR   0xFC

bool vdp2_load_snapshot(struct vdp2 *v, unsigned stage)
{
    char name[24];
    size_t size;
    memset(v, 0, sizeof *v);
    snprintf(name, sizeof name, "port/VDP2_%02u.BIN", stage);
    v->file = asset_load(name, &size);
    if (!v->file)
        return false;
    if (size != SNAP_SIZE || memcmp(v->file, "NV2S", 4) || be32(v->file + 4) != 2) {
        plat_log("%s: not a version 2 snapshot\n", name);
        vdp2_free(v);
        return false;
    }
    v->regs = v->file + SNAP_REGS;
    v->cram = v->file + SNAP_CRAM;
    v->vram = v->file + SNAP_VRAM;
    v->live = be32(v->file + 12) ? v->file + SNAP_LIVE : NULL;
    return true;
}

void vdp2_free(struct vdp2 *v)
{
    free(v->file);
    memset(v, 0, sizeof *v);
}

/* A register as the game has it: from its shadow, or without one from the
 * stage's table entry, which holds RAMCTL (0x0E) to MPOPRB (0x5E) and then
 * PRISA (0xF0) to CCRLB (0x10E). */
static unsigned reg(const struct vdp2 *v, unsigned r)
{
    if (v->live)
        return be16(v->live + r);
    if (r >= 0x0E && r < 0x60)
        return be16(v->regs + r - 0x0E);
    if (r >= 0xF0 && r < 0x110)
        return be16(v->regs + 0x52 + r - 0xF0);
    return 0;
}

static const unsigned bgon_bit[] = { 0, 1, 4 };

bool vdp2_layer_on(const struct vdp2 *v, enum vdp2_layer layer)
{
    return v->regs && (reg(v, BGON) >> bgon_bit[layer] & 1);
}

void vdp2_layer_info(const struct vdp2 *v, enum vdp2_layer layer, struct vdp2_layer_info *info)
{
    unsigned pri = layer == VDP2_NBG0 ? reg(v, PRINA) & 7 : layer == VDP2_NBG1 ? reg(v, PRINA) >> 8 & 7 : reg(v, PRIR) & 7;
    info->on = vdp2_layer_on(v, layer) && pri;
    info->priority = (uint8_t)pri;
    info->adds = (reg(v, CCCTL) >> bgon_bit[layer] & 1) && (reg(v, CCCTL) >> 8 & 1);
}

unsigned vdp2_sprite_priority(const struct vdp2 *v)
{
    /* The 3D picture is RGB dots in the sprite framebuffer, which SPCTL's
     * mixed mode gives priority register 0. */
    return reg(v, PRISA) & 7;
}

struct layer_fmt {
    bool cell16;      /* 2x2 cells: 16x16 pixels */
    bool bpp8;        /* 256 colours, else 16 */
    bool word1;       /* 1-word pattern names, else 2-word */
    bool chr12;       /* 1-word with 12-bit character numbers (no flips) */
    unsigned supp;    /* 1-word supplementary character bits from PNC */
    bool opaque;      /* BGON xxTPON: colour 0 is drawn, not transparent */
    unsigned across;  /* planes a side: 2 for NBG0-3, 4 for RBG0 */
    uint32_t page[16]; /* map page addresses of the planes, a row after another */
};

static uint32_t page_addr(unsigned mpo, unsigned mp, bool word1, bool cell16)
{
    if (cell16)
        return ((mpo << 6) | (mp & 0x3F)) * (word1 ? 0x800u : 0x1000u);
    return word1 ? (mp & 0x3F) * 0x2000u : (mp & 0x1F) * 0x4000u;
}

static struct layer_fmt layer_format(const struct vdp2 *v, enum vdp2_layer layer)
{
    struct layer_fmt f;
    unsigned chctla = reg(v, CHCTLA), chctlb = reg(v, CHCTLB);
    unsigned pnc, mpo, map;
    memset(&f, 0, sizeof f);
    f.opaque = reg(v, BGON) >> (8 + bgon_bit[layer]) & 1;
    f.across = 2;

    switch (layer) {
    case VDP2_NBG0:
        f.cell16 = chctla & 1;
        f.bpp8 = (chctla >> 4 & 7) == 1;
        pnc = reg(v, PNCN0);
        mpo = reg(v, MPOFN) & 7;
        map = MPABN0;
        break;
    case VDP2_NBG1:
        f.cell16 = chctla >> 8 & 1;
        f.bpp8 = (chctla >> 12 & 3) == 1;
        pnc = reg(v, PNCN0 + 2);
        mpo = reg(v, MPOFN) >> 4 & 7;
        map = MPABN0 + 4;
        break;
    default:
        f.cell16 = chctlb >> 8 & 1;
        f.bpp8 = (chctlb >> 12 & 7) == 1;
        pnc = reg(v, PNCR);
        mpo = reg(v, MPOFR) & 7;
        map = MPABRA;
        f.across = 4;       /* rotation parameter A's 16 planes */
        break;
    }
    f.word1 = pnc & 0x8000;
    f.chr12 = pnc & 0x4000;
    f.supp = f.chr12 ? (pnc & 0x1C) : (pnc & 0x1F);
    /* Each map register holds two planes: the first in its low byte. */
    for (unsigned i = 0; i < f.across * f.across; i++)
        f.page[i] = page_addr(mpo, reg(v, map + (i & ~1u)) >> (i & 1 ? 8 : 0), f.word1, f.cell16);
    return f;
}

static uint16_t cram_colour(const struct vdp2 *v, uint32_t pal_byte, unsigned index, bool opaque)
{
    uint32_t a = (pal_byte + index * 2) & 0xFFF;
    return index || opaque ? (uint16_t)(be16(v->cram + a) | 0x8000) : 0;
}

/* One cell at (ox, oy) of an image w across: into img as colours, or into
 * dots as the cell's own numbers. Whether it has any dot that isn't 0. */
static bool draw_cell(const struct vdp2 *v, const struct layer_fmt *f, uint32_t chr, uint32_t pal,
                      bool hflip, bool vflip, uint16_t *img, uint8_t *dots, unsigned w, unsigned ox, unsigned oy)
{
    unsigned n = f->cell16 ? 16 : 8;
    unsigned sub_bytes = f->bpp8 ? 64 : 32;
    bool any = false;
    if (chr + (f->cell16 ? 4 : 1) * sub_bytes > VRAM_SIZE)
        return false;
    for (unsigned py = 0; py < n; py++) {
        unsigned sy = vflip ? n - 1 - py : py;
        for (unsigned px = 0; px < n; px++) {
            unsigned sx = hflip ? n - 1 - px : px;
            uint32_t base = chr + ((sy >> 3) << 1 | sx >> 3) * sub_bytes;
            unsigned lx = sx & 7, ly = sy & 7, index;
            if (f->bpp8) {
                index = v->vram[base + ly * 8 + lx];
            } else {
                uint8_t b = v->vram[base + ly * 4 + (lx >> 1)];
                index = lx & 1 ? b & 15 : b >> 4;
            }
            any |= index != 0;
            if (dots)
                dots[(oy + py) * w + ox + px] = (uint8_t)index;
            else if (index || f->opaque)
                img[(oy + py) * w + ox + px] = cram_colour(v, pal, index, f->opaque);
        }
    }
    return any;
}

/* The layer's planes repeat across and down: the size of what is distinct, in
 * planes (1, 2 or 4 a side). */
static void period(const struct layer_fmt *f, unsigned *gw, unsigned *gh)
{
    unsigned n = f->across;
    for (*gw = 1; *gw < n; *gw *= 2) {
        bool same = true;
        for (unsigned i = 0; i < n * n && same; i++)
            same = f->page[i] == f->page[i - i % n + (i % n) % *gw];
        if (same)
            break;
    }
    for (*gh = 1; *gh < n; *gh *= 2) {
        bool same = true;
        for (unsigned i = 0; i < n * n && same; i++)
            same = f->page[i] == f->page[(i / n) % *gh * n + i % n];
        if (same)
            break;
    }
}

/* Draws the layer into img or dots (one is NULL). With dots, *pal is the
 * colour RAM entry of the cells' palette, or -1 if they don't share one. */
static bool build(const struct vdp2 *v, const struct layer_fmt *f, unsigned gw, unsigned gh,
                  uint16_t *img, uint8_t *dots, int *pal_entry)
{
    unsigned w = gw * 512;
    unsigned cells = f->cell16 ? 32 : 64, n = f->cell16 ? 16 : 8;
    unsigned entry = f->word1 ? 2 : 4;
    int shared = -2;        /* none seen yet */
    for (unsigned gy = 0; gy < gh; gy++)
        for (unsigned gx = 0; gx < gw; gx++) {
            uint32_t page = f->page[gy * f->across + gx];
            if (page + cells * cells * entry > VRAM_SIZE)
                continue;
            for (unsigned cy = 0; cy < cells; cy++)
                for (unsigned cx = 0; cx < cells; cx++) {
                    const uint8_t *e = v->vram + page + (cy * cells + cx) * entry;
                    uint32_t chr, pal;
                    bool hflip = false, vflip = false;
                    if (f->word1) {
                        unsigned word = be16(e);
                        unsigned num = f->chr12 ? word & 0x0FFF : word & 0x03FF;
                        if (!f->chr12) {
                            hflip = word & 0x0400;
                            vflip = word & 0x0800;
                        }
                        pal = (word >> 12 & (f->bpp8 ? 7 : 15)) * (f->bpp8 ? 512u : 32u);
                        chr = f->supp * 0x8000u + (f->cell16 ? num << 2 : num) * 0x20u;
                    } else {
                        unsigned w0 = be16(e), w1 = be16(e + 2);
                        vflip = w0 & 0x8000;
                        hflip = w0 & 0x4000;
                        pal = f->bpp8 ? (w0 >> 4 & 7) * 512u : (w0 & 0x7F) * 32u;
                        chr = (w1 & 0x7FFF) * 0x20u;
                    }
                    if (!draw_cell(v, f, chr, pal, hflip, vflip, img, dots, w, gx * 512 + cx * n, gy * 512 + cy * n))
                        continue;           /* an empty cell: its palette doesn't count */
                    if (shared == -2)
                        shared = (int)(pal / 2);
                    else if (shared != (int)(pal / 2))
                        shared = -1;
                }
        }
    if (pal_entry)
        *pal_entry = shared < 0 ? -1 : shared;
    return true;
}

uint16_t *vdp2_layer_image(const struct vdp2 *v, enum vdp2_layer layer, unsigned *w, unsigned *h)
{
    if (!vdp2_layer_on(v, layer))
        return NULL;
    struct layer_fmt f = layer_format(v, layer);
    unsigned gw, gh;
    period(&f, &gw, &gh);
    *w = gw * 512;
    *h = gh * 512;
    uint16_t *img = calloc((size_t)*w * *h, sizeof *img);
    if (img)
        build(v, &f, gw, gh, img, NULL, NULL);
    return img;
}

uint8_t *vdp2_layer_dots(const struct vdp2 *v, enum vdp2_layer layer, unsigned *w, unsigned *h, unsigned *pal_entry)
{
    if (!vdp2_layer_on(v, layer))
        return NULL;
    struct layer_fmt f = layer_format(v, layer);
    if (!f.bpp8)
        return NULL;
    unsigned gw, gh;
    int pal;
    period(&f, &gw, &gh);
    *w = gw * 512;
    *h = gh * 512;
    uint8_t *dots = calloc((size_t)*w * *h, 1);
    if (!dots)
        return NULL;
    build(v, &f, gw, gh, NULL, dots, &pal);
    if (pal < 0) {          /* cells of several palettes: not one table of 256 colours */
        free(dots);
        return NULL;
    }
    *pal_entry = (unsigned)pal;
    return dots;
}
