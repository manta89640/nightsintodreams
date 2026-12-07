/* A stage's landscape: GRD<stage>.PRS geometry and CLUTs, GTX<stage>.PRS tiles.
 * Formats: docs/landscape.md and docs/textures.md. */
#ifndef PORT_COMMON_LANDSCAPE_H
#define PORT_COMMON_LANDSCAPE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LAND_TILE_SIZE  24   /* pixels square, 4 bpp, high nibble = left pixel */
#define LAND_TILE_BYTES 288
#define LAND_FOG_LEVELS 8    /* each CLUT holds 8 fogged copies of 16 colours */
#define LAND_CLUT_BYTES 256

#define LAND_PATCH_QUADS 8     /* a patch is 8x8 quads on 9x9 vertices */
#define LAND_PATCH_VERTS 9
#define LAND_QUAD_UNITS  128   /* world units per quad side */
#define LAND_PATCH_UNITS (LAND_PATCH_QUADS * LAND_QUAD_UNITS)
#define LAND_HOLE        0xFFFFFFFFu

/* Quad flags (word 0 of a quad, docs/landscape.md) */
#define LAND_QUAD_EMPTY  0xFFFF
#define LAND_QUAD_TILE   0x07FF  /* 1-based tile table entry */
#define LAND_QUAD_HFLIP  0x1000
#define LAND_QUAD_VFLIP  0x2000
#define LAND_QUAD_FLAT   0x4000  /* one shading colour (word 1) instead of the corners' */
#define LAND_QUAD_ROT    0x8000  /* texture turned 90 degrees */

struct land_grid {
    unsigned cols, rows;       /* patches along X and Z */
    const uint8_t *cells;      /* rows * cols big-endian patch pointers */
};

struct land {
    uint8_t *grd, *gtx;
    size_t grd_size;
    unsigned n_tiles;          /* tiles in the GTX file */
    unsigned n_entries;        /* entries in the GRD tile table */
    const uint8_t *cluts;      /* the CLUT block the game copies to VDP1 VRAM */
    size_t clut_bytes;
    struct land_grid grid[2];  /* ground, then undersides (cols == 0 if absent) */
};

/* stage is the file name stem: "ALPS", "FORES", "MAGNE", "OCEAN", "RUBBE", "SNOW". */
bool land_load(struct land *l, const char *stage);
void land_free(struct land *l);

/* Tile table entry i (0-based): which tile's pixels, and the byte offset of
 * its CLUT in l->cluts (fog level n is n * 32 bytes further). */
bool land_entry(const struct land *l, unsigned i, unsigned *tile, unsigned *clut);

/* The patch at (row, col) of grid g, or NULL if there is none. */
const uint8_t *land_patch(const struct land *l, unsigned g, unsigned row, unsigned col);

/* Vertex (r, c) of a patch, rows along Z: LAND_HOLE, or a Saturn RGB555 shading
 * colour (0x4210 = neutral) in the high half and a signed height in the low half
 * (larger is higher; the scale matches LAND_QUAD_UNITS). */
uint32_t land_vertex(const uint8_t *patch, unsigned r, unsigned c);

/* Quad (r, c) of a patch: its flags word, and the flat shading colour. */
uint16_t land_quad(const uint8_t *patch, unsigned r, unsigned c, uint16_t *flat);

/* Copies the stage's tiles and CLUT block into an image of VDP1 VRAM, where
 * landscape_init puts them (0x68800 and 0x7A800). */
void land_load_vram(const struct land *l, uint8_t *vram);

/* A patch's lowest and highest vertex, for culling. */
void land_patch_heights(const uint8_t *patch, int *lo, int *hi);

#endif
