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

bool land_tiles_load(struct land_tiles *t, const char *stage)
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
    return true;

fail:
    land_tiles_free(t);
    return false;
}

void land_tiles_free(struct land_tiles *t)
{
    free(t->grd);
    free(t->gtx);
    memset(t, 0, sizeof *t);
}

bool land_entry(const struct land_tiles *t, unsigned i, unsigned *tile, unsigned *clut)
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
