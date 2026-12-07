/* Landscape textures: GTX<stage>.PRS tiles with palettes from GRD<stage>.PRS.
 * Format: docs/textures.md. */
#ifndef PORT_COMMON_LANDSCAPE_H
#define PORT_COMMON_LANDSCAPE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LAND_TILE_SIZE  24   /* pixels square, 4 bpp, high nibble = left pixel */
#define LAND_TILE_BYTES 288
#define LAND_FOG_LEVELS 8    /* each CLUT holds 8 fogged copies of 16 colours */
#define LAND_CLUT_BYTES 256

struct land_tiles {
    uint8_t *grd, *gtx;
    size_t grd_size;
    unsigned n_tiles;      /* tiles in the GTX file */
    unsigned n_entries;    /* entries in the GRD tile table */
    const uint8_t *cluts;  /* the CLUT block the game copies to VDP1 VRAM */
    size_t clut_bytes;
};

/* stage is the file name stem: "ALPS", "FORES", "MAGNE", "OCEAN", "RUBBE", "SNOW". */
bool land_tiles_load(struct land_tiles *t, const char *stage);
void land_tiles_free(struct land_tiles *t);

/* Tile table entry i (0-based): which tile's pixels, and the byte offset of
 * its CLUT in t->cluts (fog level n is n * 32 bytes further). */
bool land_entry(const struct land_tiles *t, unsigned i, unsigned *tile, unsigned *clut);

#endif
