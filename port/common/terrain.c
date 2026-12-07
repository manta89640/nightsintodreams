#include "terrain.h"

#include <string.h>

#include "be.h"
#include "hot.h"
#include "recip.h"
#include "sdiv.h"
#include "sin_lut.h"

/* Phase timing for the DSi's boot check: TERRAIN_PROFILE names a clock. */
#ifdef TERRAIN_PROFILE
uint32_t TERRAIN_PROFILE(void);
uint32_t terrain_prof[TERRAIN_PROF_PHASES];
uint32_t terrain_prof_verts, terrain_prof_quads, terrain_prof_patches;
#define PROF_COUNT(c, n) ((c) += (n))
static uint32_t prof_t;
#define PROF(i) do { uint32_t t_ = TERRAIN_PROFILE(); terrain_prof[i] += t_ - prof_t; prof_t = t_; } while (0)
#define PROF_START() (prof_t = TERRAIN_PROFILE())
#else
#define PROF(i) ((void)0)
#define PROF_START() ((void)0)
#define PROF_COUNT(c, n) ((void)0)
#endif

#define GRD_LOAD_ADDR   0x00200000u
#define VDP1_GRDA_BASE  0x05C7E800u
#define MAX_VIS_PATCHES 121

static inline int32_t mul_hi(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * (int64_t)b) >> 32);
}

static inline uint32_t mulu_hi(uint32_t a, uint32_t b)
{
    return (uint32_t)(((uint64_t)a * (uint64_t)b) >> 32);
}

static inline int32_t fx_mul(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * (int64_t)b) >> 16);
}

/* Signed 64/32 divide; the SH-2 divide unit saturates on overflow. */
static int32_t div_sat(int64_t num, int32_t den)
{
    return sdiv64_sat(num, den);
}

/* The projection's (focal << 32) / zr. With the game's focal, 0x100, and zr
 * past the near limit, it is floor(2^40 / zr), which recip40 gives exactly
 * without the divide unit. */
static inline int32_t inv_depth(int16_t focal, int32_t zr)
{
    if (focal == 0x100 && zr > 0x00100000)
        return (int32_t)recip40((uint32_t)zr);
    return div_sat((int64_t)(int32_t)focal << 32, zr);
}

static inline void put_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static inline void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/* math_sqrt (06007CF0) */
static uint32_t isqrt(uint32_t x)
{
    if (x == 0)
        return 0;
    uint32_t r = 0;
    uint32_t bit = 1u << 30;
    while (bit > x)
        bit >>= 2;
    while (bit != 0) {
        if (x >= r + bit) {
            x -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return r;
}

struct vis_patch {
    uint32_t ptr;   /* GRD address, or 0xFFFFFFFF once culled */
    int32_t x;      /* origin relative to the camera, rotated by yaw; 16.16 */
    int32_t z;
};

struct xform_vert {
    int32_t x;
    int32_t y;
    int32_t z;
    uint32_t raw;   /* GRD vertex (colour << 16 | height), or 0xFFFFFFFF once culled */
};

/* func_0600FB98: while player_y <= 0xB80, Snow swaps patches for their
 * alternates (a patch's first word) and grid 1 switches to normal winding. */
static void hook_snow(struct terrain_state *st, struct land *land,
                      const struct terrain_cam *cam,
                      struct vis_patch *vis, unsigned n_vis,
                      int16_t *grid1_winding)
{
    (void)st;
    if ((uint32_t)cam->player_y > 0x0B800000u)
        return;

    int16_t winding = -1;
    for (unsigned i = 0; i < n_vis; i++) {
        uint32_t p = vis[i].ptr;
        if (p == 0 || (p & 0x80000000u))
            continue;
        uint32_t off = p - GRD_LOAD_ADDR;
        if (off + 4 > land->grd_size)
            continue;
        uint32_t alt = be32(land->grd + off);
        if (alt != 0) {
            vis[i].ptr = alt;
            winding = 0;
        }
    }
    *grid1_winding = winding;
}

/* func_06010204: recolour a grid of vertices from normals taken by finite
 * differences. Cells are 8 bytes (colour at +0, 16.16 height at +4) and the
 * inner_w x inner_h block has a one-cell border. Light intensity indexes
 * ramp_idx, which picks a colour from ramp_col; grid 1 uses the second ramp. */
static void relight_grid(uint8_t *grid_buf, uint32_t row_stride,
                         int inner_w, int inner_h,
                         const uint8_t *grd,
                         uint32_t ramp_idx_addr, uint32_t light_addr,
                         uint32_t ramp_col_addr, uint16_t grid1)
{
    if (light_addr < GRD_LOAD_ADDR || ramp_idx_addr < GRD_LOAD_ADDR || ramp_col_addr < GRD_LOAD_ADDR)
        return;
    int32_t lx = (int32_t)be32(grd + (light_addr - GRD_LOAD_ADDR));
    int32_t ly = (int32_t)be32(grd + (light_addr - GRD_LOAD_ADDR) + 4);
    int32_t lz = (int32_t)be32(grd + (light_addr - GRD_LOAD_ADDR) + 8);

    uint8_t *above = grid_buf;
    uint8_t *row = grid_buf + row_stride;
    uint8_t *below = grid_buf + row_stride * 2u;

    for (int r = 0; r < inner_h; r++) {
        for (int c = 0; c < inner_w; c++) {
            int32_t h = (int32_t)be32(row + 12);
            if (h >= 0) {
                int32_t left  = (int32_t)be32(row + 4);
                int32_t right = (int32_t)be32(row + 20);
                int32_t up    = (int32_t)be32(above + 12);
                int32_t down  = (int32_t)be32(below + 12);

                int32_t nx = (h - left) - (h - right) + (h - left) + (right - h);
                int32_t nz = (h - up) - (up - h) + (down - h) - (h - down);
                nx = (int32_t)(int16_t)((uint32_t)nx >> 16) << 3;
                nz = (int32_t)(int16_t)((uint32_t)nz >> 16) << 3;
                int32_t ny = -4096;

                uint32_t len2 = (uint32_t)(int32_t)((int16_t)nx * (int16_t)nx)
                              + (uint32_t)(int32_t)((int16_t)ny * (int16_t)ny)
                              + (uint32_t)(int32_t)((int16_t)nz * (int16_t)nz);
                int32_t len = (int32_t)isqrt(len2);

                int32_t qx = div_sat((int64_t)(nx << 16), len);
                int32_t qy = div_sat((int64_t)(ny << 16), len);
                int32_t qz = div_sat((int64_t)(nz << 16), len);

                int64_t dot = (int64_t)lx * qx + (int64_t)ly * qy + (int64_t)lz * qz;
                int16_t colour = (int16_t)be16(row + 8);
                if (colour >= 0) {
                    int32_t d16 = (int32_t)(dot >> 16);
                    uint32_t idx = ((uint32_t)(d16 + 0x10000)) >> 9;
                    int8_t ramp = (int8_t)grd[(ramp_idx_addr - GRD_LOAD_ADDR) + idx];
                    int32_t ofs = (int32_t)ramp + (grid1 ? 64 : 0);
                    put_be16(row + 8, be16(grd + (ramp_col_addr - GRD_LOAD_ADDR) + ofs));
                }
            }
            above += 8;
            row += 8;
            below += 8;
        }
        above += 16;
        row += 16;
        below += 16;
    }
}

/* Alps: eight deformable 9x9 vertex buffers. Each frame a buffer is reset or
 * stepped according to its timer, relit, and copied into the patches it covers. */
static void hook_alps(struct terrain_state *st, struct land *land)
{
    uint32_t extra = be32(land->grd + 12);
    if (extra < GRD_LOAD_ADDR || extra - GRD_LOAD_ADDR + 32 > land->grd_size)
        return;

    if (!st->hooks_ready) {
        st->hooks_ready = true;
        uint32_t extra_off = extra - GRD_LOAD_ADDR;
        for (int i = 0; i < 8; i++)
            st->hook_ptrs[i] = be32(land->grd + extra_off + i * 4);
        for (int i = 0; i < 8; i++)
            st->alps_timer[i] = -1;

        /* Fill each buffer's heights from the grid-0 patches under it. */
        uint32_t list_off = st->hook_ptrs[7] - GRD_LOAD_ADDR;
        for (int i = 0; i < 8; i++) {
            uint32_t buf_addr = be32(land->grd + list_off + i * 4);
            uint32_t bo = buf_addr - GRD_LOAD_ADDR;
            int16_t gx0 = (int16_t)be16(land->grd + bo - 4) - 128;
            int16_t gz0 = (int16_t)be16(land->grd + bo - 2) - 128;

            uint32_t cur = bo;
            int32_t gz = gz0;
            for (int r = 0; r < 9; r++) {
                int32_t gx = gx0;
                for (int c = 0; c < 9; c++) {
                    unsigned patch_row = (unsigned)((uint16_t)gz >> 8);
                    unsigned patch_col = (unsigned)((uint16_t)gx >> 8);
                    const uint8_t *patch = land_patch(land, 0, patch_row, patch_col);
                    if (patch) {
                        unsigned vr = ((unsigned)gz & 0xE0u) >> 5;
                        unsigned vc = ((unsigned)gx & 0xE0u) >> 5;
                        uint16_t h = be16(patch + 8 + (vr * 9 + vc) * 4 + 2);
                        put_be16(land->grd + cur + 4, h);
                    }
                    gx += 32;
                    cur += 8;
                }
                gz += 32;
            }
            /* Save the inner 5x5 heights (from cell (2,2)) at +0x288. */
            uint32_t src = cur - 0x1E4;
            for (int r = 0; r < 5; r++) {
                for (int c = 0; c < 5; c++) {
                    uint32_t v = be32(land->grd + src);
                    put_be32(land->grd + cur, v);
                    src += 8;
                    cur += 4;
                }
                src += 32;
            }
        }
    }

    uint32_t list_off = st->hook_ptrs[7] - GRD_LOAD_ADDR;
    for (int i = 0; i < 8; i++) {
        int8_t timer = st->alps_timer[i];
        uint32_t buf_addr = be32(land->grd + list_off + i * 4);
        uint32_t bo = buf_addr - GRD_LOAD_ADDR;
        if (timer < 0) {
            /* Restore the saved heights. */
            uint32_t dst = bo + 0x0A4;
            uint32_t src = bo + 0x288;
            for (int r = 0; r < 5; r++) {
                for (int c = 0; c < 5; c++) {
                    put_be32(land->grd + dst + c * 8, be32(land->grd + src + c * 4));
                }
                src += 20;
                dst += 72;
            }
            st->alps_timer[i] = 0;
        } else {
            if (timer == 0)
                continue;
            timer--;
            if (timer == 0)
                continue;
            st->alps_timer[i] = timer;
            /* Add the per-frame height deltas stored at +0x2EC. */
            uint32_t dst = bo + 0x0A4;
            uint32_t src = bo + 0x2EC;
            for (int r = 0; r < 5; r++) {
                for (int c = 0; c < 5; c++) {
                    uint32_t v = be32(land->grd + dst) + be32(land->grd + src);
                    put_be32(land->grd + dst, v);
                    src += 4;
                    dst += 8;
                }
                dst += 32;
            }
        }

        relight_grid(land->grd + bo, 72, 7, 7, land->grd,
                     st->hook_ptrs[0], st->hook_ptrs[5], st->hook_ptrs[6], 0);

        /* Copy (colour, height) out, following the descriptors at +0x350:
         * target, offset, then source offset, width, height. */
        int16_t centre_h = (int16_t)be16(land->grd + bo + 0x144);
        uint32_t desc = bo + 0x350;
        for (;;) {
            uint32_t target = be32(land->grd + desc);
            uint16_t tofs = be16(land->grd + desc + 4);
            desc += 6;
            if (target & 0x80000000u)
                break;
            uint32_t to = target - GRD_LOAD_ADDR;
            int16_t cur_y = (int16_t)be16(land->grd + to);
            if (cur_y > centre_h)
                put_be16(land->grd + to, (uint16_t)centre_h);
            uint32_t dst_v = to + tofs;
            uint32_t src_v = bo + be16(land->grd + desc);
            uint16_t w = be16(land->grd + desc + 2);
            uint16_t h = be16(land->grd + desc + 4);
            desc += 6;
            for (uint16_t r = 0; r < h; r++) {
                uint32_t dv = dst_v;
                uint32_t sv = src_v;
                for (uint16_t c = 0; c < w; c++) {
                    put_be16(land->grd + dv, be16(land->grd + sv));
                    put_be16(land->grd + dv + 2, be16(land->grd + sv + 4));
                    sv += 8;
                    dv += 4;
                }
                dst_v += 36;
                src_v += 72;
            }
        }
    }
}

/* Write forest_work into the 20 patches described at hook_ptrs[7]: each takes
 * a y_min/y_max pair, then a block of vertex heights. */
static void forest_write_patches(struct terrain_state *st, struct land *land)
{
    uint32_t desc = st->hook_ptrs[7] - GRD_LOAD_ADDR;
    const uint32_t *w = st->forest_work;
    for (int i = 0; i < 20; i++) {
        uint32_t target = be32(land->grd + desc);
        uint16_t tofs = be16(land->grd + desc + 4);
        uint16_t stride = be16(land->grd + desc + 6);
        uint16_t cols = be16(land->grd + desc + 8);
        uint16_t rows = be16(land->grd + desc + 10);
        desc += 12;
        uint32_t to = target - GRD_LOAD_ADDR;
        put_be16(land->grd + to, (uint16_t)(w[0] >> 16));
        put_be16(land->grd + to + 2, (uint16_t)(w[1] >> 16));
        w += 2;
        uint32_t dv = to + tofs;
        for (uint16_t r = 0; r < rows; r++) {
            for (uint16_t c = 0; c < cols; c++) {
                put_be16(land->grd + dv, (uint16_t)((*w++) >> 16));
                dv += 4;
            }
            dv += stride;
        }
    }
}

/* Forest: once the player passes z = 0x580, part of the ground rises over a
 * few hundred frames. The table at extra+36 points to the start heights, the
 * per-frame deltas and the final heights. */
static void hook_forest(struct terrain_state *st, struct land *land,
                        const struct terrain_cam *cam)
{
    uint32_t extra = be32(land->grd + 12);
    if (extra < GRD_LOAD_ADDR || extra - GRD_LOAD_ADDR + 44 > land->grd_size)
        return;

    if (!st->hooks_ready) {
        st->hooks_ready = true;
        uint32_t extra_off = extra - GRD_LOAD_ADDR;
        for (int i = 0; i < 8; i++)
            st->hook_ptrs[i] = be32(land->grd + extra_off + i * 4);
        st->forest_state = -1;
        st->forest_reset = 0;
    }

    uint32_t extra_off = extra - GRD_LOAD_ADDR;
    uint32_t tbl_off = be32(land->grd + extra_off + 36) - GRD_LOAD_ADDR;

    if (st->forest_reset == 0) {
        st->forest_reset = -1;
        if (st->forest_state != 0) {
            st->forest_state = 0;
            uint32_t src = be32(land->grd + tbl_off) - GRD_LOAD_ADDR;
            for (size_t i = 0; i < 117 * 10 + 1; i++)
                st->forest_work[i] = be32(land->grd + src + i * 4);
            st->cam_flags_hi = 0;
            forest_write_patches(st, land);
            return;
        }
    }

    if (cam->player_x >= 0x0D000000) {
        if (st->forest_state == 1) {
            st->forest_state = 2;
            uint32_t src = be32(land->grd + tbl_off + 8) - GRD_LOAD_ADDR;
            for (size_t i = 0; i < 117 * 10 + 1; i++)
                st->forest_work[i] = be32(land->grd + src + i * 4);
            st->cam_flags_hi = 0;
            forest_write_patches(st, land);
        }
        return;
    }

    if (st->forest_pause != 0 || st->forest_state == 2)
        return;

    if (st->forest_state != 1) {
        if (cam->player_z < 0x05800000)
            return;
        st->cam_flags_hi = 0xFF;
        st->forest_state = 1;
        st->forest_delay = 0x003C;
        st->forest_step1 = 0x0186;
        st->forest_step2 = 0x0008;
    }

    if (st->forest_delay != 0) {
        st->forest_delay--;
        return;
    }

    int fast = 0;
    if (st->forest_step1 != 0) {
        st->forest_step1--;
        if (st->forest_step1 == 0)
            st->forest_delay = 30;
    } else {
        fast = 1;
        st->forest_step2--;
        if (st->forest_step2 == 0) {
            st->forest_state = 2;
            st->cam_flags_hi = 127;
        }
    }

    uint32_t src = be32(land->grd + tbl_off + 4) - GRD_LOAD_ADDR;
    for (size_t i = 0; i < 117 * 10; i++) {
        uint32_t d = be32(land->grd + src + i * 4);
        if (fast)
            d <<= 3;
        st->forest_work[i] += d;
    }
    uint32_t last_d = be32(land->grd + src + 117 * 10 * 4);
    if (fast)
        last_d <<= 2;
    st->forest_work[117 * 10] += last_d;
    forest_write_patches(st, land);
}

/* Rubber: a bounce presses a dent into the ground (func_0600FE10..func_0601017C).
 * The 11x11 vertices around it are gathered into a scratch grid (8-byte cells,
 * 88-byte rows), deformed, relit and written back. The x/z tables at hook_ptrs[1..4]
 * say which part of each patch maps to which part of the grid. */

/* func_0600FF90: the 2x2 or 3x3 patches under the dent; -1 where off the map. */
static void rubber_collect_patches(struct terrain_state *st, const struct land *land,
                                   int32_t x, int32_t z, unsigned grid_idx)
{
    const struct land_grid *grid = &land->grid[grid_idx];
    int32_t x0 = x - 112;
    int32_t z0 = z - 112;
    int32_t rx = x0 - 32;
    int32_t rz = z0 - 32;
    int ncols = ((rx & 224) == 224) ? 3 : 2;
    int nrows = ((rz & 224) == 224) ? 3 : 2;
    int32_t col0 = (int16_t)((uint32_t)rx >> 8);
    int32_t row0 = (int16_t)((uint32_t)rz >> 8);

    unsigned n = 0;
    for (int dz = 0; dz < nrows; dz++) {
        int32_t pr = row0 + dz;
        for (int dx = 0; dx < ncols; dx++) {
            int32_t pc = col0 + dx;
            uint32_t ptr = 0xFFFFFFFFu;
            if ((uint32_t)pc < grid->cols && (uint32_t)pr < grid->rows) {
                ptr = be32(grid->cells + ((unsigned)pr * grid->cols + (unsigned)pc) * 4);
            }
            st->rubber_patch_ptrs[n++] = ptr;
        }
    }
    st->rubber_patch_ptrs[n] = 0;
}

static void rubber_press(struct terrain_state *st, struct land *land,
                         int32_t x, int32_t z, int16_t amp)
{
    unsigned grid_idx = st->rubber_grid1 ? 1u : 0u;
    rubber_collect_patches(st, land, x, z, grid_idx);

    /* Save each patch's y_min/y_max. */
    for (unsigned i = 0; st->rubber_patch_ptrs[i] != 0; i++) {
        uint32_t p = st->rubber_patch_ptrs[i];
        if ((int32_t)p > 0)
            st->rubber_patch_ym[i] = be32(land->grd + (p - GRD_LOAD_ADDR) + 4);
    }

    /* func_0600FFFA: gather. */
    uint8_t scratch[121 * 8];
    for (int i = 0; i < 121; i++) {
        put_be32(scratch + i * 8, 0xFFFF0000u);
        put_be32(scratch + i * 8 + 4, 0xFFFF0000u);
    }

    int32_t x_adj = x - 112;
    int32_t z_adj = z - 112;
    uint32_t x_idx = (((uint32_t)(x_adj - 32) & 224u) >> 5) * 10u;
    uint32_t z_idx = (((uint32_t)(z_adj - 32) & 224u) >> 4) * 10u;
    const uint8_t *get_xtbl = land->grd + (st->hook_ptrs[1] - GRD_LOAD_ADDR) + x_idx;
    const uint8_t *get_ztbl = land->grd + (st->hook_ptrs[2] - GRD_LOAD_ADDR) + z_idx;

    unsigned pi = 0;
    const uint8_t *zp = get_ztbl;
    for (;;) {
        const uint8_t *xp = get_xtbl;
        for (;;) {
            int8_t patch_x = (int8_t)*xp++;
            if (patch_x < 0)
                break;
            uint32_t p = st->rubber_patch_ptrs[pi++];
            if ((int32_t)p < 0) {
                xp += 2;
                continue;
            }
            int8_t grid_x = (int8_t)*xp++;
            int8_t w = (int8_t)*xp++;
            int16_t patch_z = (int16_t)be16(zp);
            int16_t grid_z = (int16_t)be16(zp + 2);
            int16_t h = (int16_t)be16(zp + 4);

            uint8_t *src = land->grd + (p - GRD_LOAD_ADDR) + patch_x + patch_z;
            uint8_t *dst = scratch + grid_x + grid_z;
            for (int r = 0; r < h; r++) {
                uint8_t *sr = src;
                uint8_t *dr = dst;
                for (int c = 0; c < w; c++) {
                    put_be16(dr, be16(sr));
                    put_be16(dr + 4, be16(sr + 2));
                    sr += 4;
                    dr += 8;
                }
                src += 36;
                dst += 88;
            }
        }
        int16_t next_z = (int16_t)be16(zp + 6);
        zp += 6;
        if (next_z < 0)
            break;
    }

    /* Keep the undeformed grid for restoring later. */
    for (int i = 0; i < 121; i++) {
        uint16_t col = be16(scratch + i * 8);
        uint16_t ht = be16(scratch + i * 8 + 4);
        st->rubber_snap[i] = ((uint32_t)col << 16) | ht;
    }

    /* func_06010096: press a 7x7 raised-cosine dent and relight. The cosine
     * advances 1/7 turn (0x2492) per vertex, 0x125 per world unit. Cell (r, c)
     * height is at scratch + r * 88 + c * 8 + 4. */
    int32_t half_amp = (int32_t)amp >> 1;
    uint8_t *bell_ptr = scratch + 1 * 88 + 1 * 8 + 4;
    uint16_t z_phase = 0;
    if ((z_adj & 31) != 0) {
        z_phase = (uint16_t)((32 - (z_adj & 31)) * 0x0125);
        bell_ptr += 88;
    }
    uint16_t x_phase0 = 0;
    if ((x_adj & 31) != 0) {
        x_phase0 = (uint16_t)((32 - (x_adj & 31)) * 0x0125);
        bell_ptr += 8;
    }

    for (int r = 0; r < 7; r++) {
        int32_t cos_z = (int32_t)math_cos(z_phase) << 2;
        z_phase = (uint16_t)(z_phase + 0x2492u);
        int32_t row_amp = (int16_t)((uint32_t)(half_amp * cos_z) >> 16);
        row_amp = (half_amp - row_amp) >> 1;

        uint8_t *bp = bell_ptr;
        uint16_t x_phase = x_phase0;
        for (int c = 0; c < 7; c++) {
            int32_t cos_x = (int32_t)math_cos(x_phase);
            x_phase = (uint16_t)(x_phase + 0x2492u);
            int16_t cur_h = (int16_t)be16(bp);
            if (cur_h >= 0) {
                int32_t d = (int16_t)((uint32_t)(row_amp * (cos_x << 2)) >> 16);
                put_be16(bp, (uint16_t)(cur_h + (row_amp - d)));
            }
            bp += 8;
        }
        bell_ptr += 88;
    }

    /* Widen each patch's y range to take in the new centre height. */
    int16_t centre_h = (int16_t)be16(scratch + 5 * 88 + 5 * 8 + 4);
    if (centre_h >= 0) {
        for (unsigned i = 0; st->rubber_patch_ptrs[i] != 0; i++) {
            uint32_t p = st->rubber_patch_ptrs[i];
            if ((int32_t)p < 0)
                continue;
            uint8_t *ym = land->grd + (p - GRD_LOAD_ADDR) + 4;
            int16_t cur_min = (int16_t)be16(ym);
            if (centre_h <= cur_min) {
                put_be16(ym, (uint16_t)centre_h);
            } else {
                int16_t cur_max = (int16_t)be16(ym + 2);
                if (centre_h >= cur_max)
                    put_be16(ym + 2, (uint16_t)centre_h);
            }
        }
    }

    relight_grid(scratch, 88, 9, 9, land->grd,
                 st->hook_ptrs[0], st->hook_ptrs[5], st->hook_ptrs[6], st->rubber_grid1);

    /* func_0601017C: write back. */
    const uint8_t *put_xtbl = land->grd + (st->hook_ptrs[3] - GRD_LOAD_ADDR) + x_idx;
    const uint8_t *put_ztbl = land->grd + (st->hook_ptrs[4] - GRD_LOAD_ADDR) + z_idx;
    pi = 0;
    zp = put_ztbl;
    for (;;) {
        const uint8_t *xp = put_xtbl;
        for (;;) {
            int8_t patch_x = (int8_t)*xp++;
            if (patch_x < 0)
                break;
            uint32_t p = st->rubber_patch_ptrs[pi++];
            if ((int32_t)p < 0) {
                xp += 2;
                continue;
            }
            int8_t grid_x = (int8_t)*xp++;
            int8_t w = (int8_t)*xp++;
            int16_t patch_z = (int16_t)be16(zp);
            int16_t grid_z = (int16_t)be16(zp + 2);
            int16_t h = (int16_t)be16(zp + 4);

            uint8_t *dst = land->grd + (p - GRD_LOAD_ADDR) + patch_x + patch_z;
            const uint8_t *src = scratch + grid_x + grid_z;
            for (int r = 0; r < h; r++) {
                uint8_t *dr = dst;
                const uint8_t *sr = src;
                for (int c = 0; c < w; c++) {
                    put_be16(dr, be16(sr));
                    put_be16(dr + 2, be16(sr + 4));
                    sr += 8;
                    dr += 4;
                }
                dst += 36;
                src += 88;
            }
        }
        int16_t next_z = (int16_t)be16(zp + 6);
        zp += 6;
        if (next_z < 0)
            break;
    }
}

static void hook_rubber(struct terrain_state *st, struct land *land,
                        const struct terrain_cam *cam)
{
    uint32_t extra = be32(land->grd + 12);
    if (extra < GRD_LOAD_ADDR || extra - GRD_LOAD_ADDR + 28 > land->grd_size)
        return;

    if (!st->hooks_ready) {
        st->hooks_ready = true;
        uint32_t extra_off = extra - GRD_LOAD_ADDR;
        for (int i = 0; i < 7; i++)
            st->hook_ptrs[i] = be32(land->grd + extra_off + i * 4);
        st->rubber_prev_x = 0;
        st->rubber_prev_amp = 0;
        st->rubber_prev_z = 0;
        st->rubber_grid1 = 0;
        rubber_press(st, land, 0, 0, 0);
        return;
    }

    st->rubber_grid1 = cam->rubber_grid;
    int16_t x = cam->rubber_x;
    int16_t amp = cam->rubber_amp;
    int16_t z = cam->rubber_z;
    if (x == st->rubber_prev_x && amp == st->rubber_prev_amp && z == st->rubber_prev_z)
        return;

    int32_t old_x = st->rubber_prev_x;
    int32_t old_z = st->rubber_prev_z;
    st->rubber_prev_x = x;
    st->rubber_prev_amp = amp;
    st->rubber_prev_z = z;

    /* func_0600FE78: undo the previous dent. */
    int32_t ox_adj = old_x - 112;
    int32_t oz_adj = old_z - 112;
    uint32_t x_idx = (((uint32_t)(ox_adj - 32) & 224u) >> 5) * 10u;
    uint32_t z_idx = (((uint32_t)(oz_adj - 32) & 224u) >> 4) * 10u;
    const uint8_t *put_xtbl = land->grd + (st->hook_ptrs[3] - GRD_LOAD_ADDR) + x_idx;
    const uint8_t *put_ztbl = land->grd + (st->hook_ptrs[4] - GRD_LOAD_ADDR) + z_idx;

    unsigned pi = 0;
    const uint8_t *zp = put_ztbl;
    for (;;) {
        const uint8_t *xp = put_xtbl;
        for (;;) {
            int8_t patch_x = (int8_t)*xp++;
            if (patch_x < 0)
                break;
            uint32_t p = st->rubber_patch_ptrs[pi++];
            if ((int32_t)p < 0) {
                xp += 2;
                continue;
            }
            int8_t grid_x = (int8_t)*xp++;
            int8_t w = (int8_t)*xp++;
            int16_t patch_z = (int16_t)be16(zp);
            int16_t grid_z = (int16_t)be16(zp + 2);
            int16_t h = (int16_t)be16(zp + 4);

            uint8_t *dst = land->grd + (p - GRD_LOAD_ADDR) + patch_x + patch_z;
            const uint32_t *src = st->rubber_snap + ((unsigned)(uint8_t)grid_x >> 3) + ((unsigned)(uint16_t)grid_z >> 3);
            for (int r = 0; r < h; r++) {
                uint8_t *dr = dst;
                const uint32_t *sr = src;
                for (int c = 0; c < w; c++) {
                    put_be32(dr, *sr++);
                    dr += 4;
                }
                dst += 36;
                src += 11;
            }
        }
        int16_t next_z = (int16_t)be16(zp + 6);
        zp += 6;
        if (next_z < 0)
            break;
    }

    for (unsigned i = 0; st->rubber_patch_ptrs[i] != 0; i++) {
        uint32_t p = st->rubber_patch_ptrs[i];
        if ((int32_t)p > 0)
            put_be32(land->grd + (p - GRD_LOAD_ADDR) + 4, st->rubber_patch_ym[i]);
    }

    rubber_press(st, land, x, z, amp);
}

void terrain_rubber_step(struct terrain_state *st, struct land *land,
                         int16_t x, int16_t amp, int16_t z, uint16_t grid)
{
    struct terrain_cam cam;
    memset(&cam, 0, sizeof(cam));
    cam.rubber_x = x;
    cam.rubber_amp = amp;
    cam.rubber_z = z;
    cam.rubber_grid = grid;
    hook_rubber(st, land, &cam);
}

bool terrain_step_hooks(struct terrain_state *st, struct land *land,
                        const struct terrain_cam *cam)
{
    if (st->stage == 0) {
        hook_alps(st, land);
        return true;
    } else if (st->stage == 4) {
        hook_forest(st, land, cam);
        return true;
    } else if (st->stage == 8) {
        hook_rubber(st, land, cam);
        return true;
    }
    return false;
}

struct zsort_bucket {
    int16_t head; /* index into out->cmds, or -1 if empty */
    int16_t tail;
};

/* func_0600F2F0: draw one patch grid. */
PORT_HOT static void render_grid(struct terrain_state *st, struct land *land,
                        const struct terrain_cam *cam,
                        unsigned grid_idx, int16_t winding_flag,
                        int32_t z_far, int16_t fog_scale,
                        int16_t *grid1_winding_inout,
                        struct terrain_out *out,
                        struct zsort_bucket *buckets,
                        uint16_t *vdp1_left1)
{
    const struct land_grid *grid = &land->grid[grid_idx];
    if (grid->cols == 0 || grid->rows == 0)
        return;

    /* sin/cos of yaw, 16.16 */
    int32_t sin_y = (int32_t)(int16_t)((uint32_t)cam->sin_yaw >> 16) << 2;
    int32_t cos_y = (int32_t)(int16_t)((uint32_t)cam->cos_yaw >> 16) << 2;
    int32_t half_patch = 128 << 16;
    if (st->double_size != 0)
        half_patch <<= 1;

    int32_t dx0 = -cam->x + half_patch;
    int32_t dz0 = -cam->z + half_patch;
    int32_t rx = fx_mul(cos_y, dx0) - fx_mul(sin_y, dz0);
    int32_t rz = fx_mul(cos_y, dz0) + fx_mul(sin_y, dx0);

    /* One patch (256 units, 512 on Reala) along the rotated grid. */
    int32_t step_z = sin_y << 8;
    int32_t step_x = cos_y << 8;
    if (st->double_size != 0) {
        step_z <<= 1;
        step_x <<= 1;
    }

    int32_t half_step_z = step_z >> 1;
    int32_t half_step_x = step_x >> 1;
    int32_t half_off_x = half_step_x - half_step_z;
    int32_t half_off_z = half_step_z + half_step_x;

    int32_t abs_step_z = step_z >= 0 ? step_z : -step_z;
    int32_t abs_step_x = step_x >= 0 ? step_x : -step_x;
    uint32_t margin = (uint32_t)(abs_step_z + abs_step_x) >> 1;

    int32_t x_lim = st->view_half_width + (int32_t)margin;
    int32_t focal_cos = mul_hi(((int32_t)cam->focal << 18), cam->cos_pitch);
    int32_t z_max_base = z_far + focal_cos;
    int32_t z_max = z_max_base + (int32_t)margin;
    int32_t z_min_base = focal_cos - st->z_near;
    int32_t z_min = z_min_base - (int32_t)margin;

    /* Pass 1: cull patches by their centre, in 2D. */
    PROF(0);
    struct vis_patch vis[MAX_VIS_PATCHES];
    unsigned n_vis = 0;

    int32_t row_x = rx;
    int32_t row_z = rz;
    for (unsigned r = 0; r < grid->rows; r++) {
        int32_t cx = row_x;
        int32_t cz = row_z;
        for (unsigned c = 0; c < grid->cols; c++) {
            uint32_t ptr = be32(grid->cells + (r * grid->cols + c) * 4);
            if ((int32_t)ptr > 0
                && cz > z_min && cz < z_max
                && cx < x_lim && cx >= -x_lim) {
                if (n_vis < MAX_VIS_PATCHES - 1) {
                    vis[n_vis].ptr = ptr;
                    vis[n_vis].x = cx - half_off_x;
                    vis[n_vis].z = cz - half_off_z;
                    n_vis++;
                }
            }
            cx += step_x;
            cz += step_z;
        }
        row_x -= step_z;
        row_z += step_x;
    }

    PROF(1);
    if (st->stage == 0 && winding_flag == 0) {
        hook_alps(st, land);
    } else if (st->stage == 2) {
        hook_snow(st, land, cam, vis, n_vis, grid1_winding_inout);
    } else if (st->stage == 4 && winding_flag == 0) {
        hook_forest(st, land, cam);
    } else if (st->stage == 8 && winding_flag == 0) {
        hook_rubber(st, land, cam);
    }

    PROF(2);
    /* Pass 2: cull patches whose projected bounding box is off screen. */
    int32_t sin_p = cam->sin_pitch;
    int32_t cos_p = cam->cos_pitch;
    int32_t cam_y4 = cam->y << 2;

    for (unsigned i = 0; i < n_vis; i++) {
        if ((int32_t)vis[i].ptr <= 0)
            continue;
        const uint8_t *patch = land->grd + (vis[i].ptr - GRD_LOAD_ADDR);
        uint32_t y_pair = be32(patch + 4);
        int32_t y_hi = (int32_t)((y_pair >> 16) << 16) - cam_y4;
        int32_t y_lo = (int32_t)((y_pair & 0xFFFFu) << 16) - cam_y4;

        int32_t bx = vis[i].x;
        int32_t bz = vis[i].z;
        int32_t corner_x[4] = { bx, bx + step_x, bx + step_x - step_z, bx - step_z };
        int32_t corner_z[4] = { bz, bz + step_z, bz + step_z + step_x, bz + step_x };

        int32_t min_x = INT32_MAX, max_x = INT32_MIN;
        int32_t min_y = INT32_MAX, max_y = INT32_MIN;
        int32_t max_z = INT32_MIN;

        for (int corner = 0; corner < 8; corner++) {
            int ci = corner & 3;
            int32_t px = corner_x[ci];
            int32_t py = corner < 4 ? y_hi : y_lo;
            int32_t pz4 = corner_z[ci] << 2;

            int32_t yr = mul_hi(cos_p, py) - mul_hi(sin_p, pz4);
            int32_t zr = mul_hi(cos_p, pz4) + mul_hi(sin_p, py);
            if (zr <= 0x00100000)
                zr = 0x01000000; /* behind the camera: pushed out, not culled */

            int32_t inv_z = inv_depth(cam->focal, zr);
            int32_t sx = mul_hi(inv_z, px);
            int32_t inv_z_y = inv_z - (inv_z >> 3); /* 7/8 vertical scale for the pixel aspect */
            int32_t sy = mul_hi(inv_z_y, yr);

            if (sx <= min_x) min_x = sx;
            if (sx >= max_x) max_x = sx;
            if (sy <= min_y) min_y = sy;
            if (sy >= max_y) max_y = sy;
            if (zr >= max_z) max_z = zr;
        }

        if (max_z <= (32 << 16) || min_x >= 176 || max_x < -176 || min_y >= 112 || max_y < -112) {
            vis[i].ptr = 0xFFFFFFFFu;
        }
    }

    /* A quad is 1/8 of a patch. */
    int32_t qstep_z = step_z >> 3;
    int32_t qstep_x = step_x >> 3;
    int32_t qmargin = (int32_t)(margin >> 2);
    int32_t vx_lim = st->view_half_width + qmargin;
    int32_t vz_max = z_max_base + qmargin;
    int32_t vz_min = z_min_base - qmargin;

    PROF(3);
    /* Passes 3 and 4: project each patch's 9x9 vertices, then emit its 8x8 quads. */
    struct xform_vert verts[81];
    for (unsigned i = 0; i < n_vis; i++) {
        if ((int32_t)vis[i].ptr <= 0)
            continue;
        const uint8_t *patch = land->grd + (vis[i].ptr - GRD_LOAD_ADDR);

        int32_t vrow_x = vis[i].x;
        int32_t vrow_z = vis[i].z;
        for (int vr = 0; vr < 9; vr++) {
            int32_t vx = vrow_x;
            int32_t vz = vrow_z;
            for (int vc = 0; vc < 9; vc++) {
                uint32_t raw = be32(patch + 8 + (vr * 9 + vc) * 4);
                struct xform_vert *v = &verts[vr * 9 + vc];
                if (vz >= vz_max || raw == 0xFFFFFFFFu || vz <= vz_min
                    || vx < -vx_lim || vx >= vx_lim) {
                    v->raw = 0xFFFFFFFFu;
                } else {
                    v->raw = raw;
                    v->x = vx;
                    v->y = (int32_t)((raw & 0xFFFFu) << 16) - cam_y4;
                    v->z = vz;
                }
                vx += qstep_x;
                vz += qstep_z;
            }
            vrow_x -= qstep_z;
            vrow_z += qstep_x;
        }

        int surviving = 0;
        for (int vi = 0; vi < 81; vi++) {
            struct xform_vert *v = &verts[vi];
            if (v->raw == 0xFFFFFFFFu)
                continue;
            int32_t z4 = v->z << 2;
            int32_t zr = mul_hi(cos_p, z4) + mul_hi(sin_p, v->y);
            if ((uint32_t)zr > 0x0FEF0000u || zr <= 0x00100000) {
                v->raw = 0xFFFFFFFFu;
                continue;
            }
            int32_t yr = mul_hi(cos_p, v->y) - mul_hi(sin_p, z4);
            int32_t inv_z = inv_depth(cam->focal, zr);
            int32_t sx = mul_hi(inv_z, v->x);
            int32_t inv_z_y = inv_z - (inv_z >> 3);
            int32_t sy = mul_hi(inv_z_y, yr);
            v->x = sx;
            v->y = sy;
            v->z = zr;
            surviving++;
        }

        PROF(4);
        PROF_COUNT(terrain_prof_verts, surviving);
        PROF_COUNT(terrain_prof_patches, 1);
        if ((surviving >> 2) == 0)
            continue;
        PROF_COUNT(terrain_prof_quads, 64);

        const uint8_t *qptr = patch + 8 + 81 * 4;
        for (int qr = 0; qr < 8; qr++) {
            for (int qc = 0; qc < 8; qc++, qptr += 4) {
                const struct xform_vert *v0 = &verts[(qr + 1) * 9 + qc];
                const struct xform_vert *v1 = &verts[(qr + 1) * 9 + qc + 1];
                const struct xform_vert *v2 = &verts[qr * 9 + qc + 1];
                const struct xform_vert *v3 = &verts[qr * 9 + qc];

                if ((v0->raw | v1->raw | v2->raw | v3->raw) == 0xFFFFFFFFu)
                    continue;
                /* bits 0-10 tile, 12-13 flip, 14 flat shading, 15 rotate 90 */
                uint16_t quad = be16(qptr);
                if (quad == 0xFFFFu)
                    continue;

                /* Screen is 352x224, centred on 0. */
                int32_t x0 = v0->x, x1 = v1->x, x2 = v2->x, x3 = v3->x;
                if (x0 >= 176 && x1 >= 176 && x2 >= 176 && x3 >= 176) continue;
                if (x0 < -176 && x1 < -176 && x2 < -176 && x3 < -176) continue;

                int32_t y0 = v0->y, y1 = v1->y, y2 = v2->y, y3 = v3->y;
                if (y0 >= 112 && y1 >= 112 && y2 >= 112 && y3 >= 112) continue;
                if (y0 < -112 && y1 < -112 && y2 < -112 && y3 < -112) continue;

                int16_t sx0 = (int16_t)(x0 + 176), sy0 = (int16_t)(y0 + 112);
                int16_t sx1 = (int16_t)(x1 + 176), sy1 = (int16_t)(y1 + 112);
                int16_t sx2 = (int16_t)(x2 + 176), sy2 = (int16_t)(y2 + 112);
                int16_t sx3 = (int16_t)(x3 + 176), sy3 = (int16_t)(y3 + 112);

                /* Backface cull on both triangles; grid 1 winds the other way. */
                bool front;
                if (winding_flag == 0) {
                    int32_t c1 = (int32_t)(int16_t)(sx1 - sx0) * (int32_t)(int16_t)(sy2 - sy1)
                               - (int32_t)(int16_t)(sx2 - sx1) * (int32_t)(int16_t)(sy1 - sy0);
                    int32_t c2 = (int32_t)(int16_t)(sx3 - sx2) * (int32_t)(int16_t)(sy0 - sy3)
                               - (int32_t)(int16_t)(sx0 - sx3) * (int32_t)(int16_t)(sy3 - sy2);
                    front = (c1 >= 0) || (c2 >= 0);
                } else {
                    int32_t c1 = (int32_t)(int16_t)(sx1 - sx2) * (int32_t)(int16_t)(sy0 - sy1)
                               - (int32_t)(int16_t)(sx0 - sx1) * (int32_t)(int16_t)(sy1 - sy2);
                    int32_t c2 = (int32_t)(int16_t)(sx3 - sx0) * (int32_t)(int16_t)(sy2 - sy3)
                               - (int32_t)(int16_t)(sx2 - sx3) * (int32_t)(int16_t)(sy3 - sy0);
                    front = (c1 >= 0) || (c2 >= 0);
                }
                if (!front)
                    continue;

                int16_t left = (int16_t)(*vdp1_left1 - 1);
                if (left <= 0)
                    continue;
                *vdp1_left1 = (uint16_t)left;

                int32_t z_max_q = v0->z;
                if (v1->z > z_max_q) z_max_q = v1->z;
                if (v2->z > z_max_q) z_max_q = v2->z;
                if (v3->z > z_max_q) z_max_q = v3->z;

                /* Tile ids are 1-based; the tile table starts at 0x10. */
                uint16_t tile_id = quad & 0x07FFu;
                const uint8_t *tile = land->grd + 0x0C + (size_t)tile_id * 4;
                uint16_t colr = be16(tile);
                uint16_t srca = be16(tile + 2);

                /* Fog picks one of 8 CLUTs, 32 bytes (4 colr units) apart. */
                int32_t z_fog = z_max_q - ((int32_t)cam->focal << 16);
                if (z_fog > 0) {
                    uint32_t f = mulu_hi((uint32_t)(int32_t)fog_scale, (uint32_t)z_fog);
                    if (f > 28u) f = 28u;
                    f &= 28u;
                    colr = (uint16_t)(colr + f);
                }

                unsigned cmd_idx = out->count++;
                struct terrain_cmd *cmd = &out->cmds[cmd_idx];
                cmd->ctrl = (uint16_t)(0x1002u | ((quad >> 8) & 0x30u));
                cmd->link = 0;
                cmd->pmod = st->cmdpmod;
                cmd->colr = colr;
                cmd->srca = srca;
                cmd->size = st->cmdsize;

                uint16_t flat_g = be16(qptr + 2);
                if (quad & 0x8000u) {
                    cmd->xa = sx1; cmd->ya = sy1;
                    cmd->xb = sx2; cmd->yb = sy2;
                    cmd->xc = sx3; cmd->yc = sy3;
                    cmd->xd = sx0; cmd->yd = sy0;
                    if (quad & 0x4000u) {
                        cmd->gouraud[0] = cmd->gouraud[1] = cmd->gouraud[2] = cmd->gouraud[3] = flat_g;
                    } else {
                        cmd->gouraud[0] = (uint16_t)(v1->raw >> 16);
                        cmd->gouraud[1] = (uint16_t)(v2->raw >> 16);
                        cmd->gouraud[2] = (uint16_t)(v3->raw >> 16);
                        cmd->gouraud[3] = (uint16_t)(v0->raw >> 16);
                    }
                } else {
                    cmd->xa = sx0; cmd->ya = sy0;
                    cmd->xb = sx1; cmd->yb = sy1;
                    cmd->xc = sx2; cmd->yc = sy2;
                    cmd->xd = sx3; cmd->yd = sy3;
                    if (quad & 0x4000u) {
                        cmd->gouraud[0] = cmd->gouraud[1] = cmd->gouraud[2] = cmd->gouraud[3] = flat_g;
                    } else {
                        cmd->gouraud[0] = (uint16_t)(v0->raw >> 16);
                        cmd->gouraud[1] = (uint16_t)(v1->raw >> 16);
                        cmd->gouraud[2] = (uint16_t)(v2->raw >> 16);
                        cmd->gouraud[3] = (uint16_t)(v3->raw >> 16);
                    }
                }

                cmd->grda = (uint16_t)((VDP1_GRDA_BASE + cmd_idx * 8u) >> 3);

                uint32_t bucket = ((((uint32_t)z_max_q >> 16) + 16u) & ~7u) >> 3;
                if (bucket >= TERRAIN_ZSORT_BUCKETS)
                    bucket = TERRAIN_ZSORT_BUCKETS - 1;
                cmd->z_bucket = (uint16_t)bucket;

                /* Newest first within a bucket. */
                struct zsort_bucket *bk = &buckets[bucket];
                if (bk->head >= 0) {
                    uint32_t old_addr = st->list1_base + (uint32_t)bk->head * 32u;
                    cmd->link = (uint16_t)((old_addr - st->list0_base) >> 3);
                } else {
                    bk->tail = (int16_t)cmd_idx;
                }
                bk->head = (int16_t)cmd_idx;
            }
        }
        PROF(5);
    }
}

void terrain_init(struct terrain_state *st, uint8_t stage,
                  uint32_t list0_base, uint32_t list1_base, uint16_t vdp1_left1)
{
    memset(st, 0, sizeof *st);
    st->stage = stage;
    st->list0_base = list0_base;
    st->list1_base = list1_base;
    st->vdp1_left1 = vdp1_left1;

    if (stage == 7) {
        st->cmdsize = 0x0630;
        st->double_size = -1;
        st->view_half_width = 0x08000000;
        st->z_near = 0x00800000;
    } else {
        st->cmdsize = 0x0318;
        st->double_size = 0;
        st->view_half_width = 0x023C0000;
        st->z_near = 0x01500000;
    }
    st->cmdpmod = (stage == 10) ? 0x108Cu : 0x10CCu;
}

void terrain_render(struct terrain_state *st, struct land *land,
                    const struct terrain_cam *cam, struct terrain_out *out)
{
    PROF_START();
    out->count = 0;
    out->gouraud_bytes = 0;

    struct zsort_bucket buckets[TERRAIN_ZSORT_BUCKETS];
    for (unsigned i = 0; i < TERRAIN_ZSORT_BUCKETS; i++) {
        buckets[i].head = -1;
        buckets[i].tail = -1;
    }

    /* Scaled so fog would reach 32 at the far clip; it is capped at 28. */
    int32_t z_far = cam->far_clip - ((int32_t)cam->focal << 16);
    int32_t fog_div = (int32_t)((uint32_t)z_far >> 19);
    int16_t fog_scale = (int16_t)div_sat(0x00040000, fog_div);

    uint16_t left1 = st->vdp1_left1;
    int16_t grid1_winding = -1;

    render_grid(st, land, cam, 0, 0, z_far, fog_scale, &grid1_winding, out, buckets, &left1);
    if (land->grid[1].cols > 0 && land->grid[1].rows > 0) {
        render_grid(st, land, cam, 1, grid1_winding, z_far, fog_scale, &grid1_winding, out, buckets, &left1);
    }

    out->vdp1_left1_end = left1;
    out->gouraud_bytes = out->count * 8u;

    /* vdp1_cmdlist_end: chain the buckets, far to near. */
    unsigned order_n = 0;
    int prev_tail = -1;
    for (int b = TERRAIN_ZSORT_BUCKETS - 1; b >= 0; b--) {
        if (buckets[b].head < 0)
            continue;
        if (prev_tail >= 0) {
            uint32_t head_addr = st->list1_base + (uint32_t)buckets[b].head * 32u;
            out->cmds[prev_tail].link = (uint16_t)((head_addr - st->list0_base) >> 3);
        }
        int cur = buckets[b].head;
        for (;;) {
            out->linked_order[order_n++] = (uint16_t)cur;
            if (cur == buckets[b].tail)
                break;
            uint32_t next_addr = st->list0_base + ((uint32_t)out->cmds[cur].link << 3);
            cur = (int)((next_addr - st->list1_base) / 32u);
        }
        prev_tail = buckets[b].tail;
    }
    if (prev_tail >= 0) {
        uint32_t end_addr = st->list1_base + (uint32_t)out->count * 32u;
        out->cmds[prev_tail].link = (uint16_t)((end_addr - st->list0_base) >> 3);
    }
    PROF(6);
}
