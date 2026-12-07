#include "landscape.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asset.h"
#include "be.h"
#include "platform/platform.h"

#define GRD_LOAD_ADDR  0x00200000u /* lwram_buf: GRD pointers are absolute */
#define GTX_VRAM_ADDR  0x68800u    /* where GTX lands in VDP1 VRAM */
#define CLUT_VRAM_ADDR 0x7A800u    /* where the CLUT block lands */
#define CLUT_COPY_SIZE 0x4000u
#define PATCH_BYTES    0x24C

bool land_load(struct land *t, const char *stage)
{
    char name[16];
    size_t gtx_size;

    memset(t, 0, sizeof *t);
    snprintf(name, sizeof name, "GRD%s.PRS", stage);
    t->grd = asset_load(name, &t->grd_size);
    snprintf(name, sizeof name, "GTX%s.PRS", stage);
    t->gtx = asset_load(name, &gtx_size);
    if (!t->grd || !t->gtx || t->grd_size < 16)
        goto fail;

    uint32_t table_end = be32(t->grd) - GRD_LOAD_ADDR;
    uint32_t cluts = be32(t->grd + 8) - GRD_LOAD_ADDR;
    if (table_end < 16 || table_end > t->grd_size || cluts >= t->grd_size) {
        plat_log("GRD%s: unexpected header\n", stage);
        goto fail;
    }
    t->n_tiles = gtx_size / LAND_TILE_BYTES;
    t->n_entries = (table_end - 16) / 4;
    t->cluts = t->grd + cluts;
    /* The game copies 16 KB whatever the file holds; some stages end sooner. */
    t->clut_bytes = t->grd_size - cluts < CLUT_COPY_SIZE ? t->grd_size - cluts : CLUT_COPY_SIZE;

    for (unsigned g = 0; g < 2; g++) {
        uint32_t p = be32(t->grd + g * 4);
        if (p == 0xFFFFFFFFu)
            continue;
        p -= GRD_LOAD_ADDR;
        if (p + 4 > t->grd_size)
            goto bad;
        unsigned cols = be16(t->grd + p), rows = be16(t->grd + p + 2);
        if (p + 4 + (size_t)cols * rows * 4 > t->grd_size)
            goto bad;
        t->grid[g] = (struct land_grid){ cols, rows, t->grd + p + 4 };
    }
    return true;

bad:
    plat_log("GRD%s: bad patch grid\n", stage);

fail:
    land_free(t);
    return false;
}

void land_free(struct land *t)
{
    free(t->grd);
    free(t->gtx);
    memset(t, 0, sizeof *t);
}

bool land_entry(const struct land *t, unsigned i, unsigned *tile, unsigned *clut)
{
    if (i >= t->n_entries)
        return false;
    /* { CMDCOLR, CMDSRCA }: VDP1 VRAM addresses divided by 8 */
    const uint8_t *e = t->grd + 16 + i * 4;
    uint32_t colr = be16(e) * 8u, srca = be16(e + 2) * 8u;
    if (srca < GTX_VRAM_ADDR || colr < CLUT_VRAM_ADDR)
        return false;
    uint32_t pix = srca - GTX_VRAM_ADDR, pal = colr - CLUT_VRAM_ADDR;
    if (pix % LAND_TILE_BYTES || pix / LAND_TILE_BYTES >= t->n_tiles ||
        pal + LAND_CLUT_BYTES > t->clut_bytes)
        return false;
    *tile = pix / LAND_TILE_BYTES;
    *clut = pal;
    return true;
}

const uint8_t *land_patch(const struct land *l, unsigned g, unsigned row, unsigned col)
{
    const struct land_grid *grid = &l->grid[g];
    if (g > 1 || row >= grid->rows || col >= grid->cols)
        return NULL;
    uint32_t p = be32(grid->cells + (row * grid->cols + col) * 4);
    if (p == 0 || (p & 0x80000000u))
        return NULL;
    p -= GRD_LOAD_ADDR;
    if (p + PATCH_BYTES > l->grd_size)
        return NULL;
    return l->grd + p;
}

uint32_t land_vertex(const uint8_t *patch, unsigned r, unsigned c)
{
    return be32(patch + 8 + (r * LAND_PATCH_VERTS + c) * 4);
}

uint16_t land_quad(const uint8_t *patch, unsigned r, unsigned c, uint16_t *flat)
{
    const uint8_t *q = patch + 0x14C + (r * LAND_PATCH_QUADS + c) * 4;
    *flat = be16(q + 2);
    return be16(q);
}

void land_patch_heights(const uint8_t *patch, int *lo, int *hi)
{
    *lo = (int16_t)be16(patch + 4);
    *hi = (int16_t)be16(patch + 6);
}

void land_load_vram(const struct land *l, uint8_t *vram)
{
    size_t tiles = (size_t)l->n_tiles * LAND_TILE_BYTES;
    if (tiles > CLUT_VRAM_ADDR - GTX_VRAM_ADDR)
        tiles = CLUT_VRAM_ADDR - GTX_VRAM_ADDR;
    memcpy(vram + GTX_VRAM_ADDR, l->gtx, tiles);
    memcpy(vram + CLUT_VRAM_ADDR, l->cluts, l->clut_bytes);
}
