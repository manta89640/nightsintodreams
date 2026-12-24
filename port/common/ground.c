/* asm/game/0601030C.s */
#include "ground.h"

#include <stddef.h>

#include "be.h"
#include "mtx.h"

#define GRD_BASE    0x00200000u
#define RD_HDR_BASE 0x06098000u

static const uint8_t *grd_at(const struct ground *g, uint32_t addr, uint32_t len)
{
    if (!g->grd || addr < GRD_BASE || addr - GRD_BASE + len > g->grd_size) {
        return NULL;
    }
    return g->grd + (addr - GRD_BASE);
}

static const uint8_t *rd_at(const struct ground *g, uint32_t addr, uint32_t len)
{
    if (!g->rd_hdr || addr < RD_HDR_BASE || addr - RD_HDR_BASE + len > g->rd_hdr_size) {
        return NULL;
    }
    return g->rd_hdr + (addr - RD_HDR_BASE);
}

/* Snow (stage 2) overhang tables in 0NIGHTS: D_06010F70 / D_06011000 (8 strips,
 * 8 verts/slice) and D_06011080 / D_06011120 (9 strips, 18 verts/slice). */
static const int32_t snow_bridge_bbox[4] = {
    0x11630000, 0x16FD0000, 0x06830000, 0x117D0000
};
static const uint32_t snow_bridge_strips[8][4] = {
    { 0x16DF0000u, 0x08130000u, 0x0C1F0000u, 0x0609ACB0u },
    { 0x16E00000u, 0x07600000u, 0x0DE00000u, 0x0609B5FCu },
    { 0x16200000u, 0x06200000u, 0x10C00000u, 0x0609BF48u },
    { 0x13400000u, 0x05E00000u, 0x10E00000u, 0x0609C894u },
    { 0x12000000u, 0x077F0000u, 0x0EC00000u, 0x0609CE60u },
    { 0x11800000u, 0x08C00000u, 0x0C600000u, 0x0609DA4Cu },
    { 0x11800000u, 0x0A400000u, 0x09200000u, 0x0609E638u },
    { 0x11E00000u, 0x0A9F0000u, 0x06E00000u, 0x0609EB24u },
};
static const int32_t snow_bridge_boxes[8][4] = {
    { 0x16C20000, 0x16FC0000, 0x0B9F0000, 0x0CA10000 },
    { 0x16C30000, 0x16FD0000, 0x0CA00000, 0x0F220000 },
    { 0x149F0000, 0x16FD0000, 0x0F200000, 0x117D0000 },
    { 0x123B0000, 0x14A00000, 0x0F340000, 0x117D0000 },
    { 0x11630000, 0x12780000, 0x0DFE0000, 0x0F350000 },
    { 0x11630000, 0x119D0000, 0x0ABE0000, 0x0DFF0000 },
    { 0x11630000, 0x119D0000, 0x077E0000, 0x0ABF0000 },
    { 0x11630000, 0x127F0000, 0x06830000, 0x077F0000 },
};

static const int32_t snow_cave_bbox[4] = {
    0x02400000, 0x0BBF0000, 0x01DF0000, 0x10FF0000
};
static const uint32_t snow_cave_strips[9][4] = {
    { 0x09200000u, 0x0ACA0000u, 0x0DA00000u, 0x060A4804u },
    { 0x09200000u, 0x0B950000u, 0x0BE00000u, 0x060A5204u },
    { 0x0AE00000u, 0x0C810000u, 0x0BE00000u, 0x060A5C04u },
    { 0x0B000000u, 0x0D010000u, 0x0D800000u, 0x060A6310u },
    { 0x0A600000u, 0x0D910000u, 0x0FA00000u, 0x060A6D10u },
    { 0x07A00000u, 0x0E890000u, 0x0FA00000u, 0x060A7710u },
    { 0x06600000u, 0x0FDD0000u, 0x033F0000u, 0x060A8110u },
    { 0x03A00000u, 0x0F660000u, 0x033F0000u, 0x060A8B10u },
    { 0x03A00000u, 0x0FF20000u, 0x06000000u, 0x060A9510u },
};
static const int32_t snow_cave_boxes[9][4] = {
    { 0x08400000, 0x0A030000, 0x0CBF0000, 0x0E7F0000 },
    { 0x08400000, 0x0A010000, 0x0B000000, 0x0CC10000 },
    { 0x09FF0000, 0x0BBF0000, 0x0B000000, 0x0CC10000 },
    { 0x0A400000, 0x0BBF0000, 0x0CBF0000, 0x0E410000 },
    { 0x08FF0000, 0x0BBF0000, 0x0E3F0000, 0x10FF0000 },
    { 0x06410000, 0x09010000, 0x0E3E0000, 0x10FF0000 },
    { 0x04FF0000, 0x07C00000, 0x01DF0000, 0x04A10000 },
    { 0x02400000, 0x05010000, 0x01DF0000, 0x04A00000 },
    { 0x02400000, 0x05020000, 0x049F0000, 0x075F0000 },
};

static int snow_edge_ge0(const uint8_t *va, const uint8_t *vb, int32_t lx, int32_t lz)
{
    int32_t ax = (int32_t)be32(va);
    int32_t az = (int32_t)be32(va + 8);
    int32_t bx = (int32_t)be32(vb);
    int32_t bz = (int32_t)be32(vb + 8);
    int32_t a = math_mul_hi(bx - ax, lz - az);
    int32_t b = math_mul_hi(-(bz - az), lx - ax);
    return (int32_t)((uint32_t)a + (uint32_t)b) >= 0;
}

static int32_t snow_plane_y(const uint8_t *v5, const uint8_t *v6, const uint8_t *v7,
                            int32_t oy, int32_t lx, int32_t lz)
{
    int32_t r8  = (int16_t)be16(v6);
    int32_t r9  = (int16_t)be16(v6 + 4);
    int32_t r10 = (int16_t)be16(v6 + 8);
    int32_t r11 = (int16_t)be16(v5);
    int32_t r12 = (int16_t)be16(v5 + 4);
    int32_t r13 = (int16_t)be16(v5 + 8);
    r8 -= r11; r9 -= r12; r10 -= r13;
    r11 -= (int16_t)be16(v7);
    r12 -= (int16_t)be16(v7 + 4);
    r13 -= (int16_t)be16(v7 + 8);

    int32_t nx = (int32_t)(int16_t)r10 * (int32_t)(int16_t)r12 -
                 (int32_t)(int16_t)r9  * (int32_t)(int16_t)r13;
    int32_t ny = (int32_t)(int16_t)r8  * (int32_t)(int16_t)r13 -
                 (int32_t)(int16_t)r10 * (int32_t)(int16_t)r11;
    int32_t nz = (int32_t)(int16_t)r9  * (int32_t)(int16_t)r11 -
                 (int32_t)(int16_t)r8  * (int32_t)(int16_t)r12;

    int32_t px = (int16_t)be16(v5);
    int32_t py = (int16_t)((uint32_t)((int32_t)be32(v5 + 4) + oy) >> 16);
    int32_t pz = (int16_t)be16(v5 + 8);
    int32_t qx = (int16_t)((uint32_t)lx >> 16);
    int32_t qz = (int16_t)((uint32_t)lz >> 16);

    int32_t num = (int32_t)(int16_t)nx * px +
                  (int32_t)(int16_t)ny * py +
                  (int32_t)(int16_t)nz * pz -
                  ((int32_t)(int16_t)nx * qx + (int32_t)(int16_t)nz * qz);
    int32_t q = (ny != 0) ? (num / ny) : 0;
    return (int32_t)((uint32_t)q << 16);
}

/* func_06010658 / func_06010804: Snow's 8 sled/bridge overhang strips. */
static int snow_bridge_height(const struct ground *g, int32_t x, int32_t z, int32_t *out_y)
{
    if (x < snow_bridge_bbox[0] || x > snow_bridge_bbox[1] ||
        z < snow_bridge_bbox[2] || z > snow_bridge_bbox[3]) {
        return 0;
    }
    int idx = -1;
    for (int i = 0; i < 8; i++) {
        if (x >= snow_bridge_boxes[i][0] && x <= snow_bridge_boxes[i][1] &&
            z >= snow_bridge_boxes[i][2] && z <= snow_bridge_boxes[i][3]) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        return 0;
    }
    int32_t lx = x - (int32_t)snow_bridge_strips[idx][0];
    int32_t oy = (int32_t)snow_bridge_strips[idx][1];
    int32_t lz = z - (int32_t)snow_bridge_strips[idx][2];
    const uint8_t *mesh = rd_at(g, snow_bridge_strips[idx][3], 8);
    if (!mesh) {
        return 0;
    }
    uint32_t vaddr = be32(mesh);
    int n = (int)(be32(mesh + 4) & 0xFFFFu) - 1;
    for (int k = 0; k < n; k++) {
        uint32_t base = vaddr + 12u + (uint32_t)k * 96u;
        const uint8_t *v5 = rd_at(g, base, 192);
        if (!v5) {
            return 0;
        }
        const uint8_t *v7 = v5 + 84;
        const uint8_t *v6 = v5 + 96;
        const uint8_t *v8 = v7 + 96;
        if (snow_edge_ge0(v7, v5, lx, lz) &&
            snow_edge_ge0(v5, v6, lx, lz) &&
            snow_edge_ge0(v6, v8, lx, lz) &&
            snow_edge_ge0(v8, v7, lx, lz)) {
            *out_y = snow_plane_y(v5, v6, v7, oy, lx, lz);
            return 1;
        }
    }
    return 0;
}

/* func_060109B0: Snow's 9 cave ceiling overhang strips. */
static int snow_cave_height(const struct ground *g, int32_t x, int32_t z, int32_t *out_y)
{
    if (x < snow_cave_bbox[0] || x > snow_cave_bbox[1] ||
        z < snow_cave_bbox[2] || z > snow_cave_bbox[3]) {
        return 0;
    }
    int idx = -1;
    for (int i = 0; i < 9; i++) {
        if (x >= snow_cave_boxes[i][0] && x <= snow_cave_boxes[i][1] &&
            z >= snow_cave_boxes[i][2] && z <= snow_cave_boxes[i][3]) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        return 0;
    }
    int32_t lx = x - (int32_t)snow_cave_strips[idx][0];
    int32_t oy = (int32_t)snow_cave_strips[idx][1];
    int32_t lz = z - (int32_t)snow_cave_strips[idx][2];
    const uint8_t *mesh = rd_at(g, snow_cave_strips[idx][3], 8);
    if (!mesh) {
        return 0;
    }
    uint32_t vaddr = be32(mesh);
    int n = (int)(be32(mesh + 4) & 0xFFFFu) - 1;
    for (int k = 0; k < n; k++) {
        uint32_t base = vaddr + 12u + (uint32_t)k * 216u;
        const uint8_t *v7 = rd_at(g, base, 432);
        if (!v7) {
            return 0;
        }
        const uint8_t *v5 = v7 + 204;
        const uint8_t *v6 = v5 + 216;
        const uint8_t *v8 = v7 + 216;
        if (snow_edge_ge0(v7, v5, lx, lz) &&
            snow_edge_ge0(v5, v6, lx, lz) &&
            snow_edge_ge0(v6, v8, lx, lz) &&
            snow_edge_ge0(v8, v7, lx, lz)) {
            v5 = v7 + 12;
            v6 = v8 + 12;
            for (int j = 0; j < 16; j++) {
                if (snow_edge_ge0(v5, v6, lx, lz)) {
                    break;
                }
                v5 += 12; v6 += 12; v7 += 12; v8 += 12;
            }
            *out_y = snow_plane_y(v5, v6, v7, oy, lx, lz);
            return 1;
        }
    }
    return 0;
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
    if ((g->stage & 1) && g->stage != 7) {      /* func_0601040C: only one boss has a landscape */
        *floor_y = 1;
        *ceil_y = 0x04000000;
        return;
    }
    if (g->stage == 2) {
        /* func_06010348: Snow's overhangs. */
        if (x >= 0x0A000000 && x < 0x0DC00000 && z >= 0x0A800000 && z < 0x14A00000) {
            int32_t s = ground_sample(g, 1, x, z, -1);
            if (s >= self_y) {
                *floor_y = 0;
                *ceil_y = s;
                solid_boxes(g, x, z, self_y, floor_y, ceil_y);
                return;
            }
        }
        int32_t hy;
        if (snow_bridge_height(g, x, z, &hy)) {
            if ((uint32_t)hy >= (uint32_t)self_y) {
                *floor_y = ground_sample(g, 1, x, z, 0);
                *ceil_y = hy;
            } else {
                *floor_y = hy;
                *ceil_y = ground_sample(g, 0, x, z, 0x3FFFFFFF);
            }
            solid_boxes(g, x, z, self_y, floor_y, ceil_y);
            return;
        }
        if (snow_cave_height(g, x, z, &hy)) {
            *floor_y = ground_sample(g, 1, x, z, 0);
            *ceil_y = hy;
            solid_boxes(g, x, z, self_y, floor_y, ceil_y);
            return;
        }
    }
    *floor_y = ground_sample(g, 1, x, z, 0);
    *ceil_y = ground_sample(g, 0, x, z, 0x3FFFFFFF);
    solid_boxes(g, x, z, self_y, floor_y, ceil_y);
}

uint32_t ground_surface(const struct ground *g, int32_t x, int32_t z, int32_t self_y)
{
    int which = 0;
    if (g->stage == 2) {
        /* func_06010BA4 */
        int32_t hy;
        if (snow_bridge_height(g, x, z, &hy) && (uint32_t)hy >= (uint32_t)self_y) {
            return 72u;
        }
        if (x >= 0x0A000000 && x < 0x0DC00000 && z >= 0x0A800000 && z < 0x14A00000) {
            int32_t s = ground_sample(g, 1, x, z, -1);
            if (s >= self_y) {
                which = 1;
            }
        }
    }
    const uint8_t *hdr = grd_at(g, GRD_BASE, 8);
    if (!hdr) {
        return 0;
    }
    const uint8_t *grid = grd_at(g, be32(hdr + (which ? 4 : 0)), 4);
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
