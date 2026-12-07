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
#define SNAP_SIZE  (SNAP_VRAM + 0x80000)
#define VRAM_SIZE  0x80000u

/* Offsets in a vdp2_stage_reg_table entry */
#define REG_BGON   0x12
#define REG_CHCTLA 0x1A
#define REG_CHCTLB 0x1C
#define REG_PNC    0x22   /* PNCN0..3, PNCR */
#define REG_MPOFN  0x2E
#define REG_MPOFR  0x30
#define REG_MPN    0x32   /* map page per plane: NBG0 A-D, NBG1 A-D, ... */
#define REG_MPR    0x42   /* RBG0 parameter A planes, then B */

bool vdp2_load_snapshot(struct vdp2 *v, unsigned stage)
{
    char name[24];
    size_t size;
    memset(v, 0, sizeof *v);
    snprintf(name, sizeof name, "port/VDP2_%02u.BIN", stage);
    v->file = asset_load(name, &size);
    if (!v->file)
        return false;
    if (size != SNAP_SIZE || memcmp(v->file, "NV2S", 4) || be32(v->file + 4) != 1) {
        plat_log("%s: not a version 1 snapshot\n", name);
        vdp2_free(v);
        return false;
    }
    v->regs = v->file + SNAP_REGS;
    v->cram = v->file + SNAP_CRAM;
    v->vram = v->file + SNAP_VRAM;
    return true;
}

void vdp2_free(struct vdp2 *v)
{
    free(v->file);
    memset(v, 0, sizeof *v);
}

static const unsigned bgon_bit[] = { 0, 1, 4 };

bool vdp2_layer_on(const struct vdp2 *v, enum vdp2_layer layer)
{
    return v->regs && (be16(v->regs + REG_BGON) >> bgon_bit[layer] & 1);
}

struct layer_fmt {
    bool cell16;      /* 2x2 cells: 16x16 pixels */
    bool bpp8;        /* 256 colours, else 16 */
    bool word1;       /* 1-word pattern names, else 2-word */
    bool chr12;       /* 1-word with 12-bit character numbers (no flips) */
    unsigned supp;    /* 1-word supplementary character bits from PNC */
    bool opaque;      /* BGON xxTPON: colour 0 is drawn, not transparent */
    uint32_t page[4]; /* map page addresses of planes A-D */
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
    unsigned chctla = be16(v->regs + REG_CHCTLA), chctlb = be16(v->regs + REG_CHCTLB);
    f.opaque = be16(v->regs + REG_BGON) >> (8 + bgon_bit[layer]) & 1;
    unsigned pnc, mpo, mp[4];
    const uint8_t *mpn = v->regs + REG_MPN, *mpr = v->regs + REG_MPR;

    switch (layer) {
    case VDP2_NBG0:
        f.cell16 = chctla & 1;
        f.bpp8 = (chctla >> 4 & 7) == 1;
        pnc = be16(v->regs + REG_PNC);
        mpo = be16(v->regs + REG_MPOFN) & 7;
        for (int i = 0; i < 4; i++)
            mp[i] = mpn[i];
        break;
    case VDP2_NBG1:
        f.cell16 = chctla >> 8 & 1;
        f.bpp8 = (chctla >> 12 & 7) == 1;
        pnc = be16(v->regs + REG_PNC + 2);
        mpo = be16(v->regs + REG_MPOFN) >> 4 & 7;
        for (int i = 0; i < 4; i++)
            mp[i] = mpn[4 + i];
        break;
    default:
        f.cell16 = chctlb >> 8 & 1;
        f.bpp8 = (chctlb >> 12 & 7) == 1;
        pnc = be16(v->regs + REG_PNC + 8);
        mpo = be16(v->regs + REG_MPOFR) & 7;
        for (int i = 0; i < 4; i++)
            mp[i] = mpr[i];
        /* Parameter A filling planes A-C with one page while B differs: B is the lower half
         * (docs/vdp2.md) */
        if (mp[0] == mp[1] && mp[1] == mp[2] && mpr[4] != mp[0])
            mp[2] = mp[3] = mpr[4], mp[1] = mp[0];
        break;
    }
    f.word1 = pnc & 0x8000;
    f.chr12 = pnc & 0x4000;
    f.supp = f.chr12 ? (pnc & 0x1C) : (pnc & 0x1F);
    for (int i = 0; i < 4; i++)
        f.page[i] = page_addr(mpo, mp[i], f.word1, f.cell16);
    return f;
}

static uint16_t cram_colour(const struct vdp2 *v, uint32_t pal_byte, unsigned index, bool opaque)
{
    uint32_t a = (pal_byte + index * 2) & 0xFFF;
    return index || opaque ? (uint16_t)(be16(v->cram + a) | 0x8000) : 0;
}

/* One cell into the image at (ox, oy). */
static void draw_cell(const struct vdp2 *v, const struct layer_fmt *f, uint32_t chr, uint32_t pal,
                      bool hflip, bool vflip, uint16_t *img, unsigned w, unsigned ox, unsigned oy)
{
    unsigned n = f->cell16 ? 16 : 8;
    unsigned sub_bytes = f->bpp8 ? 64 : 32;
    if (chr + (f->cell16 ? 4 : 1) * sub_bytes > VRAM_SIZE)
        return;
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
            if (index || f->opaque)
                img[(oy + py) * w + ox + px] = cram_colour(v, pal, index, f->opaque);
        }
    }
}

uint16_t *vdp2_layer_image(const struct vdp2 *v, enum vdp2_layer layer, unsigned *w, unsigned *h)
{
    if (!vdp2_layer_on(v, layer))
        return NULL;
    struct layer_fmt f = layer_format(v, layer);

    /* A layer is a 2x2 arrangement of planes, often repeating: keep the distinct ones. */
    unsigned gw = 2, gh = 2;
    if (f.page[0] == f.page[1] && f.page[0] == f.page[2])
        gw = gh = 1;
    else if (f.page[0] == f.page[1])
        gw = 1;
    else if (f.page[0] == f.page[2])
        gh = 1;
    *w = gw * 512;
    *h = gh * 512;

    uint16_t *img = calloc((size_t)*w * *h, sizeof *img);
    if (!img)
        return NULL;

    unsigned cells = f.cell16 ? 32 : 64, n = f.cell16 ? 16 : 8;
    unsigned entry = f.word1 ? 2 : 4;
    for (unsigned gy = 0; gy < gh; gy++)
        for (unsigned gx = 0; gx < gw; gx++) {
            uint32_t page = f.page[gy * 2 + gx];
            if (page + cells * cells * entry > VRAM_SIZE)
                continue;
            for (unsigned cy = 0; cy < cells; cy++)
                for (unsigned cx = 0; cx < cells; cx++) {
                    const uint8_t *e = v->vram + page + (cy * cells + cx) * entry;
                    uint32_t chr, pal;
                    bool hflip = false, vflip = false;
                    if (f.word1) {
                        unsigned word = be16(e);
                        if (!word)
                            continue;
                        unsigned num = f.chr12 ? word & 0x0FFF : word & 0x03FF;
                        if (!f.chr12) {
                            hflip = word & 0x0400;
                            vflip = word & 0x0800;
                        }
                        pal = (word >> 12 & (f.bpp8 ? 7 : 15)) * (f.bpp8 ? 512u : 32u);
                        chr = f.supp * 0x8000u + (f.cell16 ? num << 2 : num) * 0x20u;
                    } else {
                        unsigned w0 = be16(e), w1 = be16(e + 2);
                        if (!w0 && !w1)
                            continue;
                        vflip = w0 & 0x8000;
                        hflip = w0 & 0x4000;
                        pal = f.bpp8 ? (w0 >> 4 & 7) * 512u : (w0 & 0x7F) * 32u;
                        chr = (w1 & 0x7FFF) * 0x20u;
                    }
                    draw_cell(v, &f, chr, pal, hflip, vflip, img, *w, gx * 512 + cx * n, gy * 512 + cy * n);
                }
        }
    return img;
}
