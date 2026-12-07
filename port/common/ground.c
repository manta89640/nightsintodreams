/* asm/game/0601030C.s */
#include "ground.h"

#include <stddef.h>

#include "be.h"
#include "mtx.h"

#define GRD_BASE 0x00200000u

static const uint8_t *grd_at(const struct ground *g, uint32_t addr, uint32_t len)
{
    if (!g->grd || addr < GRD_BASE || addr - GRD_BASE + len > g->grd_size) {
        return NULL;
    }
    return g->grd + (addr - GRD_BASE);
}

/* A grid is (cols, rows) then rows of patch pointers; the game reaches the
 * rows through a table landscape_init builds (D_060D930C, D_060D9414). */
static const uint8_t *cell_at(const struct ground *g, const uint8_t *grid, int32_t x, int32_t z)
{
    uint32_t cols = be16(grid);
    uint32_t addr = (uint32_t)(grid - g->grd) + GRD_BASE + 4u +
                    (((uint32_t)z >> 24) * cols + ((uint32_t)x >> 24)) * 4u;
    return grd_at(g, addr, 4);
}

/* func_060104EC. A patch covers 0x01000000 (256 units) square as 9x9
 * vertex heights after an 8-byte header, -1 marking a hole. */
int32_t ground_sample(const struct ground *g, int which, int32_t x, int32_t z, int32_t dflt)
{
    const uint8_t *hdr = grd_at(g, GRD_BASE, 8);
    if (!hdr) {
        return dflt;
    }
    const uint8_t *grid = grd_at(g, be32(hdr + (which ? 4 : 0)), 4);
    if (!grid) {
        return dflt;
    }
    uint32_t cols = (uint32_t)be16(grid) << 24;
    uint32_t rows = (uint32_t)be16(grid + 2) << 24;
    if ((uint32_t)x >= cols || (uint32_t)z >= rows) {
        return dflt;
    }
    const uint8_t *cell = cell_at(g, grid, x, z);
    if (!cell) {
        return dflt;
    }
    uint32_t patch = be32(cell);
    if ((int32_t)patch <= 0) {
        return dflt;
    }
    uint32_t zr = ((uint32_t)z >> 16) & 0xE0u;  /* vertex row * 32 */
    uint32_t xc = ((uint32_t)x >> 16) & 0xE0u;  /* vertex column * 32 */
    const uint8_t *v = grd_at(g, patch + 8 + zr + (zr >> 3) + (xc >> 3), 44);
    if (!v) {
        return dflt;
    }
    uint32_t h00 = be32(v), h01 = be32(v + 4), h10 = be32(v + 36), h11 = be32(v + 40);
    if (h10 == 0xFFFFFFFFu || h11 == 0xFFFFFFFFu || h01 == 0xFFFFFFFFu || h00 == 0xFFFFFFFFu) {
        return dflt;
    }

    /* Bilinear, in steps of 1/32 of a quad. */
    int32_t fz = (int32_t)(((uint32_t)z >> 16) & 31u);
    int32_t fx = (int32_t)(((uint32_t)x >> 16) & 31u);
    int32_t left = (int32_t)(h00 << 16);
    left += fz * math_mul_hi(0x08000000, (int32_t)(h10 << 16) - left);
    int32_t right = (int32_t)(h01 << 16);
    right += fz * math_mul_hi(0x08000000, (int32_t)(h11 << 16) - right);
    uint32_t y = (uint32_t)(left + fx * math_mul_hi(0x08000000, right - left));
    return (int32_t)(y >> 2);
}

/* func_06010594: the first box of a solid object that (x, z) is in replaces
 * the ceiling if the asker is below the object, else the floor if higher.
 * Boxes are searched from the last when the asker is above the object. */
static void solid_boxes(const struct ground *g, int32_t x, int32_t z, int32_t self_y,
                        int32_t *floor_y, int32_t *ceil_y)
{
    for (unsigned k = 0; k < g->n_solids; k++) {
        const struct ground_box *b = &g->solids[k];
        int32_t lx, lz;
        if (b->rot_y != 0) {
            int32_t s, c;
            math_sincos(b->rot_y, &s, &c);
            int32_t dx = x - b->x;
            int32_t dz = z - b->z;
            /* Into the object's frame, in whole units. */
            lx = math_mul_hi(c << 2, dx) - math_mul_hi(s << 2, dz);
            lz = math_mul_hi(c << 2, dz) + math_mul_hi(s << 2, dx);
        } else {
            lx = (int16_t)((uint32_t)(x - b->x) >> 16);
            lz = (int16_t)((uint32_t)(z - b->z) >> 16);
        }
        int n = (int16_t)be16(b->boxes);
        const uint8_t *e = b->boxes + 2;
        int step = 12;
        if (self_y > b->y) {
            e += (n - 1) * 12;
            step = -12;
        }
        for (; n > 0; n--, e += step) {
            int32_t x0 = (int16_t)be16(e + 4), z0 = (int16_t)be16(e + 6);
            int32_t x1 = (int16_t)be16(e + 8), z1 = (int16_t)be16(e + 10);
            if (x0 > lx || z0 > lz || lx > x1 || lz > z1) {
                continue;
            }
            int32_t top = b->y + (int32_t)((uint32_t)(int16_t)be16(e + 2) << 16);
            if (step >= 0) {
                if (!(top > *ceil_y)) {
                    *ceil_y = top;
                }
            } else if (!(*floor_y > top)) {
                *floor_y = top;
            }
            return;
        }
    }
}

void ground_height(const struct ground *g, int32_t x, int32_t z, int32_t self_y,
                   int32_t *floor_y, int32_t *ceil_y)
{
    *floor_y = ground_sample(g, 1, x, z, 0);
    *ceil_y = ground_sample(g, 0, x, z, 0x3FFFFFFF);
    solid_boxes(g, x, z, self_y, floor_y, ceil_y);
}

uint32_t ground_surface(const struct ground *g, int32_t x, int32_t z, int32_t self_y)
{
    (void)self_y;
    const uint8_t *hdr = grd_at(g, GRD_BASE, 8);
    if (!hdr) {
        return 0;
    }
    const uint8_t *grid = grd_at(g, be32(hdr), 4);
    if (!grid) {
        return 0;
    }
    uint32_t cols = (uint32_t)be16(grid) << 24;
    uint32_t rows = (uint32_t)be16(grid + 2) << 24;
    if ((uint32_t)x >= cols || (uint32_t)z >= rows) {
        return 0;
    }
    const uint8_t *cell = cell_at(g, grid, x, z);
    if (!cell) {
        return 0;
    }
    uint32_t patch = be32(cell);
    if ((int32_t)patch <= 0) {
        return 0;
    }
    /* After the 9x9 heights, 8x8 quad words; the tile table entry is in the
     * low 11 bits. */
    uint32_t off = (((uint32_t)z >> 16) & 0xE0u) + ((((uint32_t)x >> 16) >> 3) & 28u) + 0x14C;
    const uint8_t *q = grd_at(g, patch + off, 2);
    if (!q || be16(q) == 0xFFFFu) {
        return 0;
    }
    return be16(q) & 0x07FFu;
}
