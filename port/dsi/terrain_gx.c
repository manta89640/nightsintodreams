#include <nds.h>
#include <stdlib.h>
#include <string.h>

#include "common/be.h"
#include "common/hot.h"
#include "platform/platform.h"
#include "terrain_gx.h"
#include "vdp1_gx.h"

#define GRD_LOAD_ADDR 0x00200000u
#ifndef TGX_DEBUG
#define TGX_DEBUG 0      /* experiments: 1 no grid 1, 2 full detail to 1008 units and nothing past */
#endif
#define PACK(a, b, c, d) \
    ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define FIFO_MTX_MODE     REG2ID(MATRIX_CONTROL)
#define FIFO_MTX_STORE    REG2ID(MATRIX_STORE)
#define FIFO_MTX_RESTORE  REG2ID(MATRIX_RESTORE)
#define FIFO_MTX_LOAD_4x4 REG2ID(MATRIX_LOAD4x4)
#define FIFO_MTX_LOAD_4x3 REG2ID(MATRIX_LOAD4x3)
#define FIFO_MTX_SCALE    REG2ID(MATRIX_SCALE)
#define FIFO_MTX_TRANS    REG2ID(MATRIX_TRANSLATE)

/* Distance thresholds (world units, 1 patch = 256) for the 5 LOD bands. */
/* Full detail as far as the DS's polygon store allows: Alps keeps 4400 of its
 * 6144 vertices with full detail to 1008 units, so about 1100 is the most. */
#define LOD0_DIST 1100    /* < 1100: 8x8 full Saturn detail, at most */
#define LOD1_DIST 1800    /* < 1800: 4x4 baked atlas quad strips */
#define LOD2_DIST 3000    /* < 3000: 2x2 baked atlas quad strips */
#define LOD3_DIST 4500    /* < 4500: 1x1 baked atlas quad (grid0 only) */
                          /* >=4096: 2x2 super-patch untextured (grid0 only) */
#define GRID1_MAX_DIST 3000

/* Atlas dimensions: 256x256 4-bpp = 32 KB, 32x32 slots of 8x8 texels. */
#define ATLAS_W 256
#define ATLAS_H 256
#define ATLAS_SLOTS 1024

#define MAX_PATCHES 1400   /* grid0 + grid1 + Snow alt patches */
#define MAX_QT_NODES 2048  /* quadtree nodes per grid */
#define MAX_VIS_PER_LOD 512

static inline uint32_t vtx10(int x, int y, int z)
{
    if (x < -512) x = -512; else if (x > 511) x = 511;
    if (y < -512) y = -512; else if (y > 511) y = 511;
    if (z < -512) z = -512; else if (z > 511) z = 511;
    return ((uint32_t)(x & 0x3FF)) | ((uint32_t)(y & 0x3FF) << 10) | ((uint32_t)(z & 0x3FF) << 20);
}

static const uint8_t twice[32] = {
    0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30,
    31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31,
};

static inline uint32_t vertex_colour(uint32_t g)
{
    return twice[g & 31] | ((uint32_t)twice[(g >> 5) & 31] << 5) |
           ((uint32_t)twice[(g >> 10) & 31] << 10);
}

static inline uint16_t mul_rgb555(uint16_t base, uint32_t g)
{
    uint32_t vc = vertex_colour(g);
    unsigned r = ((base & 31) * (vc & 31)) >> 5;
    unsigned gr = (((base >> 5) & 31) * ((vc >> 5) & 31)) >> 5;
    unsigned b = (((base >> 10) & 31) * ((vc >> 10) & 31)) >> 5;
    return (uint16_t)(r | (gr << 5) | (b << 10));
}

struct gx_patch {
    uint32_t grd_off;        /* byte offset in land->grd */
    uint32_t hash;           /* quick change detector for deformable stages */
    uint32_t lod_off[4];     /* word offset into dl_pool */
    uint16_t lod_words[4];   /* word count in dl_pool */
    uint16_t lod_polys[4];   /* quad count for stats */
    int16_t row, col;
    int16_t y_min, y_max, y_mid;
    uint8_t y_shift;         /* height shift so (h - y_mid) >> (1 + y_shift) fits VTX_10 */
    uint8_t grid;            /* 0 or 1 */
    uint16_t atlas_slot;
    uint16_t avg_rgb;        /* average tile RGB555 for LOD4 */
    int16_t alt_idx;         /* Snow alternate patch index, or -1 (none), -2 (hide) */
    bool full;               /* all 64 quads there: coarse levels stand for it whole */
};

struct qt_node {
    int16_t r0, c0;
    int16_t size;            /* in patches: 1, 2, 4, 8, 16, 32, 64 */
    int16_t y_min, y_max;
    int16_t child[4];        /* indices into qt[g], or -1 */
    int16_t patch_idx;       /* valid when size == 1, else -1 */
    /* LOD4 super-patch (valid on grid 0 when size == 2): */
    uint32_t lod4_off;
    uint16_t lod4_words;
    int16_t lod4_ymid;
    uint8_t lod4_yshift;
};

/* Stage-wide pre-baked state (lives in DSi 16 MB main RAM). */
static struct gx_patch *patches;
static unsigned n_patches;
static struct qt_node *qt[2];
static unsigned qt_count[2];
static int16_t qt_root[2];

static uint32_t *dl_pool;
static uint32_t dl_cap, dl_used;

static uint32_t atlas_tex_param;
static uint32_t atlas_pal_base;
static bool atlas_ready;
static bool gx_ready;
static int32_t fog_far;                 /* the far edge the fog table was made for */
static void set_bands(void);
static int16_t stage_double_size;
static uint16_t stage_cmdsize;
static uint16_t stage_cmdpmod;
static uint8_t stage_id;

/* Per-tile precomputed average colour & atlas palette index. */
static uint16_t *tile_avg_rgb;
static uint8_t *tile_pal_idx;
static unsigned n_tile_entries;

/* Dynamic patch re-bake scratch (for Alps / Forest / Rubber deformed patches). */
#define DYN_WORDS 16384
static uint32_t dyn_buf[DYN_WORDS];
static uint32_t dyn_used;

/* Ensure dl_pool has room for at least `need` more words. */
static bool dl_grow(uint32_t need)
{
    if (dl_used + need <= dl_cap)
        return true;
    uint32_t new_cap = dl_cap ? dl_cap : (256 * 1024);
    while (new_cap < dl_used + need)
        new_cap *= 2;
    uint32_t *p = realloc(dl_pool, (size_t)new_cap * 4);
    if (!p)
        return false;
    dl_pool = p;
    dl_cap = new_cap;
    return true;
}

static uint32_t patch_hash(const uint8_t *p)
{
    /* Fast sample across the 81 vertices (every 4th word + y_min/y_max). */
    uint32_t h = be32(p + 4);
    for (unsigned i = 0; i < 81; i += 4)
        h = h * 2654435761u ^ be32(p + 8 + i * 4);
    return h;
}

static uint8_t calc_y_shift(int16_t y_min, int16_t y_max)
{
    int32_t half = ((int32_t)y_max - (int32_t)y_min + 1) >> 1;
    uint8_t s = 0;
    /* In VTX_10 (4.6 fixed), 1 GX unit = 128 stored height units = 64 VTX_10 units,
     * so ly = (h - y_mid) >> (1 + s). Needs |ly| <= 511. */
    while ((half >> (1 + s)) > 500 && s < 4)
        s++;
    return s;
}

/* Compute average RGB555 of each tile-table entry and quantise a 16-colour
 * palette for the baked distant patch atlas. */
static bool build_atlas(const struct land *land)
{
    n_tile_entries = land->n_entries;
    tile_avg_rgb = calloc(n_tile_entries ? n_tile_entries : 1, sizeof *tile_avg_rgb);
    tile_pal_idx = calloc(n_tile_entries ? n_tile_entries : 1, sizeof *tile_pal_idx);
    if (!tile_avg_rgb || !tile_pal_idx)
        return false;

    /* Step 1: average RGB555 for every tile table entry (fog level 0). */
    for (unsigned i = 0; i < n_tile_entries; i++) {
        unsigned tile, clut;
        if (!land_entry(land, i, &tile, &clut)) {
            tile_avg_rgb[i] = 0x4210;
            continue;
        }
        const uint8_t *pix = land->gtx + (size_t)tile * LAND_TILE_BYTES;
        const uint8_t *pal = land->cluts + clut;
        uint32_t sr = 0, sg = 0, sb = 0, cnt = 0;
        for (unsigned k = 0; k < LAND_TILE_BYTES; k++) {
            uint8_t b = pix[k];
            for (int nib = 0; nib < 2; nib++) {
                unsigned idx = nib ? (b & 15) : (b >> 4);
                if (idx == 0)
                    continue;
                uint16_t c = be16(pal + idx * 2) & 0x7FFF;
                sr += c & 31;
                sg += (c >> 5) & 31;
                sb += (c >> 10) & 31;
                cnt++;
            }
        }
        if (cnt == 0) {
            uint16_t c = be16(pal) & 0x7FFF;
            tile_avg_rgb[i] = c;
        } else {
            tile_avg_rgb[i] = (uint16_t)((sr / cnt) | ((sg / cnt) << 5) | ((sb / cnt) << 10));
        }
    }

    /* Step 2: 15-colour k-means (index 0 = black) over the tile averages. */
    uint16_t pal16[16];
    pal16[0] = 0;
    for (unsigned k = 1; k < 16; k++) {
        unsigned idx = n_tile_entries ? ((k - 1) * n_tile_entries / 15) : 0;
        pal16[k] = n_tile_entries ? tile_avg_rgb[idx] : 0x4210;
    }
    for (int iter = 0; iter < 4; iter++) {
        uint32_t sum_r[16] = { 0 }, sum_g[16] = { 0 }, sum_b[16] = { 0 }, cnt[16] = { 0 };
        for (unsigned i = 0; i < n_tile_entries; i++) {
            uint16_t c = tile_avg_rgb[i];
            int cr = c & 31, cg = (c >> 5) & 31, cb = (c >> 10) & 31;
            int best = 1, best_d = 0x7FFFFFFF;
            for (int k = 1; k < 16; k++) {
                int pr = pal16[k] & 31, pg = (pal16[k] >> 5) & 31, pb = (pal16[k] >> 10) & 31;
                int d = (cr - pr) * (cr - pr) + (cg - pg) * (cg - pg) + (cb - pb) * (cb - pb);
                if (d < best_d) {
                    best_d = d;
                    best = k;
                }
            }
            tile_pal_idx[i] = (uint8_t)best;
            sum_r[best] += (uint32_t)cr;
            sum_g[best] += (uint32_t)cg;
            sum_b[best] += (uint32_t)cb;
            cnt[best]++;
        }
        for (int k = 1; k < 16; k++) {
            if (cnt[k]) {
                pal16[k] = (uint16_t)((sum_r[k] / cnt[k]) |
                                      ((sum_g[k] / cnt[k]) << 5) |
                                      ((sum_b[k] / cnt[k]) << 10));
            }
        }
    }

    /* Step 3: paint each patch's 8x8 quad colours into the 256x256 4-bpp atlas. */
    uint8_t *pix = calloc(ATLAS_W * ATLAS_H / 2, 1);
    if (!pix)
        return false;

    for (unsigned pi = 0; pi < n_patches; pi++) {
        struct gx_patch *gp = &patches[pi];
        if (gp->atlas_slot >= ATLAS_SLOTS)
            continue;
        const uint8_t *p = land->grd + gp->grd_off;
        const uint8_t *qptr = p + 8 + 81 * 4;
        unsigned sx = (gp->atlas_slot & 31u) * 8u;
        unsigned sy = (gp->atlas_slot >> 5) * 8u;
        uint32_t ar = 0, ag = 0, ab = 0, ac = 0;
        for (unsigned qr = 0; qr < 8; qr++) {
            for (unsigned qc = 0; qc < 8; qc++, qptr += 4) {
                uint16_t w0 = be16(qptr);
                uint8_t idx = 1;
                if (w0 != 0xFFFFu) {
                    unsigned tid = (w0 & 0x07FFu);
                    if (tid > 0 && tid <= n_tile_entries) {
                        idx = tile_pal_idx[tid - 1];
                        uint16_t rgb = tile_avg_rgb[tid - 1];
                        ar += rgb & 31;
                        ag += (rgb >> 5) & 31;
                        ab += (rgb >> 10) & 31;
                        ac++;
                    }
                }
                unsigned x = sx + qc;
                unsigned y = sy + qr;
                unsigned byte_i = (y * ATLAS_W + x) >> 1;
                if (x & 1)
                    pix[byte_i] = (uint8_t)((pix[byte_i] & 0x0F) | (idx << 4));
                else
                    pix[byte_i] = (uint8_t)((pix[byte_i] & 0xF0) | (idx & 0x0F));
            }
        }
        gp->avg_rgb = ac ? (uint16_t)((ar / ac) | ((ag / ac) << 5) | ((ab / ac) << 10)) : 0x4210;
    }

    atlas_ready = vdp1_gx_alloc_atlas(ATLAS_W, ATLAS_H, pix, pal16,
                                      &atlas_tex_param, &atlas_pal_base);
    free(pix);
    return atlas_ready;
}

/* Helper: fetch a patch vertex's raw word, or fall back to nearest valid vertex
 * inside a coarse LOD sub-block so silhouettes never spike to -1. */
/* Whether quad (qr, qc) of a patch is drawn at all: it has a tile and its four
 * corners are there. */
static bool quad_present(const uint8_t *patch, int qr, int qc)
{
    if (be16(patch + 8 + 81 * 4 + (qr * 8 + qc) * 4) == 0xFFFFu)
        return false;
    return (be32(patch + 8 + ((qr + 1) * 9 + qc) * 4) | be32(patch + 8 + ((qr + 1) * 9 + qc + 1) * 4) |
            be32(patch + 8 + (qr * 9 + qc + 1) * 4) | be32(patch + 8 + (qr * 9 + qc) * 4)) != 0xFFFFFFFFu;
}

/* The shade a corner of quad (qr, qc) is drawn with: the quad's own if it is
 * flat-shaded (bit 14), else the vertex's. */
static uint16_t corner_shade(const uint8_t *patch, int qr, int qc, uint32_t vertex_g)
{
    const uint8_t *q = patch + 8 + 81 * 4 + (qr * 8 + qc) * 4;
    return (be16(q) & 0x4000u) ? be16(q + 2) : (uint16_t)vertex_g;
}

static uint32_t sample_vert(const uint8_t *patch, int vr, int vc, int step)
{
    uint32_t raw = be32(patch + 8 + (vr * 9 + vc) * 4);
    if (raw != 0xFFFFFFFFu)
        return raw;
    for (int d = 1; d <= step; d++) {
        for (int dr = -d; dr <= d; dr++) {
            int r = vr + dr;
            if (r < 0 || r > 8) continue;
            for (int dc = -d; dc <= d; dc++) {
                int c = vc + dc;
                if (c < 0 || c > 8) continue;
                raw = be32(patch + 8 + (r * 9 + c) * 4);
                if (raw != 0xFFFFFFFFu)
                    return raw;
            }
        }
    }
    return 0xFFFFFFFFu;
}

struct sort_quad {
    uint32_t key;    /* tparam ^ pal for state sorting */
    uint32_t tparam;
    uint32_t pal;
    uint8_t qr, qc;
    uint16_t w0, flat_g;
};

/* A patch near the camera: its vertices' depth in front of the camera, world
 * units. Like the Saturn (terrain.c), a quad with a corner 16 units or less
 * in front is left out whole; the DS would clip it to the near plane and show
 * the inside of what the camera is up against. */
struct near_ctx {
    int32_t depth[81];
};

/* Bake LOD0 (8x8 full Saturn detail, texture-sorted, VTX_10) into `dst`.
 * Returns word count written and quad count in `*out_polys`. */
static unsigned bake_lod0(const struct land *land, const struct gx_patch *gp,
                          uint32_t *dst, unsigned max_words, uint16_t *out_polys,
                          const struct near_ctx *near)
{
    const uint8_t *patch = land->grd + gp->grd_off;
    const uint8_t *qptr = patch + 8 + 81 * 4;
    struct sort_quad sq[64];
    unsigned nq = 0;

    for (unsigned qr = 0; qr < 8; qr++) {
        for (unsigned qc = 0; qc < 8; qc++, qptr += 4) {
            uint16_t w0 = be16(qptr);
            if (w0 == 0xFFFFu)
                continue;
            uint32_t r0 = be32(patch + 8 + ((qr + 1) * 9 + qc) * 4);
            uint32_t r1 = be32(patch + 8 + ((qr + 1) * 9 + qc + 1) * 4);
            uint32_t r2 = be32(patch + 8 + (qr * 9 + qc + 1) * 4);
            uint32_t r3 = be32(patch + 8 + (qr * 9 + qc) * 4);
            if ((r0 | r1 | r2 | r3) == 0xFFFFFFFFu)
                continue;
            if (near && (near->depth[(qr + 1) * 9 + qc] <= 16 || near->depth[(qr + 1) * 9 + qc + 1] <= 16 ||
                         near->depth[qr * 9 + qc + 1] <= 16 || near->depth[qr * 9 + qc] <= 16))
                continue;
            uint16_t tid = w0 & 0x07FFu;
            const uint8_t *tile = land->grd + 0x0C + (size_t)tid * 4;
            uint16_t colr = be16(tile);
            uint16_t srca = be16(tile + 2);
            uint32_t tparam = vdp1_gx_tex_param(srca, stage_cmdsize, stage_cmdpmod);
            int32_t loff = vdp1_gx_lut_offset(colr);
            uint32_t pal = (loff >= 0) ? ((uint32_t)loff >> 4) : 0;
            if (!tparam || loff < 0)
                continue;
            sq[nq].tparam = tparam;
            sq[nq].pal = pal;
            sq[nq].key = (tparam & 0xFFFFu) | (pal << 16);
            sq[nq].qr = (uint8_t)qr;
            sq[nq].qc = (uint8_t)qc;
            sq[nq].w0 = w0;
            sq[nq].flat_g = be16(qptr + 2);
            nq++;
        }
    }
    *out_polys = (uint16_t)nq;
    if (nq == 0)
        return 0;

    /* Insertion sort by (pal, tparam) to minimize texture/palette switches. */
    for (unsigned i = 1; i < nq; i++) {
        struct sort_quad tmp = sq[i];
        unsigned j = i;
        while (j > 0 && sq[j - 1].key > tmp.key) {
            sq[j] = sq[j - 1];
            j--;
        }
        sq[j] = tmp;
    }

    uint32_t *o = dst;
    uint32_t *end = dst + max_words;
    uint32_t tw = ((stage_cmdsize >> 8) & 0x3Fu) * 8u;
    uint32_t th = stage_cmdsize & 0xFFu;
    int32_t y_mid = gp->y_mid;
    int y_sh = 1 + gp->y_shift;
    if (stage_double_size)
        y_sh++;

    *o++ = PACK(FIFO_BEGIN, 0, 0, 0);
    *o++ = GL_QUADS;
    uint32_t cur_t = ~0u, cur_p = ~0u;

    for (unsigned i = 0; i < nq; i++) {
        if (o + 20 > end)
            break;
        const struct sort_quad *q = &sq[i];
        if (q->tparam != cur_t || q->pal != cur_p) {
            *o++ = PACK(FIFO_TEX_FORMAT, FIFO_PAL_FORMAT, 0, 0);
            *o++ = cur_t = q->tparam;
            *o++ = cur_p = q->pal;
        }
        int qr = q->qr, qc = q->qc;
        const int vr[4] = { qr + 1, qr + 1, qr, qr };
        const int vc[4] = { qc, qc + 1, qc + 1, qc };
        uint32_t raw[4];
        for (int k = 0; k < 4; k++)
            raw[k] = be32(patch + 8 + (vr[k] * 9 + vc[k]) * 4);

        uint32_t u0 = 0, u1 = tw << 4, v0 = 0, v1 = th << 4;
        if (q->w0 & 0x1000u) { uint32_t t = u0; u0 = u1; u1 = t; }
        if (q->w0 & 0x2000u) { uint32_t t = v0; v0 = v1; v1 = t; }
        const uint32_t uv[4] = {
            (v0 << 16) | u0, (v0 << 16) | u1, (v1 << 16) | u1, (v1 << 16) | u0
        };

        int rot = (q->w0 & 0x8000u) ? 1 : 0;
        uint32_t col[4], pos[4];
        for (int k = 0; k < 4; k++) {
            int s = (k + rot) & 3;
            uint32_t g = (q->w0 & 0x4000u) ? q->flat_g : (raw[s] >> 16);
            col[k] = vertex_colour(g);
            int16_t h = (int16_t)(raw[s] & 0xFFFFu);
            int lx = (vc[s] - 4) << 6;
            int ly = ((int32_t)h - y_mid) >> y_sh;
            int lz = (vr[s] - 4) << 6;
            pos[k] = vtx10(lx, ly, lz);
        }

        /* 12 commands = 3 full header words + 12 params = 15 words. */
        o[0] = PACK(FIFO_COLOR, FIFO_TEX_COORD, FIFO_VERTEX10, FIFO_COLOR);
        o[1] = col[0]; o[2] = uv[0]; o[3] = pos[0]; o[4] = col[1];
        o[5] = PACK(FIFO_TEX_COORD, FIFO_VERTEX10, FIFO_COLOR, FIFO_TEX_COORD);
        o[6] = uv[1]; o[7] = pos[1]; o[8] = col[2]; o[9] = uv[2];
        o[10] = PACK(FIFO_VERTEX10, FIFO_COLOR, FIFO_TEX_COORD, FIFO_VERTEX10);
        o[11] = pos[2]; o[12] = col[3]; o[13] = uv[3]; o[14] = pos[3];
        o += 15;
    }
    *o++ = PACK(FIFO_END, 0, 0, 0);
    return (unsigned)(o - dst);
}

/* Bake LOD1 (step=2, 4x4), LOD2 (step=4, 2x2), or LOD3 (step=8, 1x1) using the
 * shared baked atlas and GL_QUAD_STRIPs. Assumes atlas texture/pal is already bound. */
static unsigned bake_lod_strip(const struct land *land, const struct gx_patch *gp,
                               int step, uint32_t *dst, unsigned max_words,
                               uint16_t *out_polys)
{
    const uint8_t *patch = land->grd + gp->grd_off;
    uint32_t *o = dst;
    uint32_t *end = dst + max_words;
    unsigned sx = (gp->atlas_slot & 31u) * 8u;
    unsigned sy = (gp->atlas_slot >> 5) * 8u;
    int32_t y_mid = gp->y_mid;
    int y_sh = 1 + gp->y_shift;
    if (stage_double_size)
        y_sh++;

    /* A coarse cell is drawn only if every quad it stands for is there: the
     * patches at an island's edge or under an overhang are partly empty, and
     * filling them would stretch the land over the gaps. */
    bool quad_ok[8][8];
    for (int qr = 0; qr < 8; qr++)
        for (int qc = 0; qc < 8; qc++)
            quad_ok[qr][qc] = quad_present(patch, qr, qc);

    unsigned polys = 0;
    for (int r = 0; r < 8; r += step) {
        bool in_strip = false;
        for (int c = 0; c < 8; c += step) {
            bool ok = true;
            for (int qr = r; qr < r + step && ok; qr++)
                for (int qc = c; qc < c + step && ok; qc++)
                    ok = quad_ok[qr][qc];
            if (!ok) {
                if (in_strip && o < end)
                    *o++ = PACK(FIFO_END, 0, 0, 0);
                in_strip = false;
                continue;
            }
            /* columns c (if the strip starts here) and c + step */
            for (int cc = in_strip ? c + step : c; cc <= c + step; cc += step) {
                if (o + 12 > end)
                    goto full;
                if (!in_strip) {
                    *o++ = PACK(FIFO_BEGIN, 0, 0, 0);
                    *o++ = GL_QUAD_STRIP;
                    in_strip = true;
                }
                uint32_t ra = be32(patch + 8 + (r * 9 + cc) * 4);
                uint32_t rb = be32(patch + 8 + ((r + step) * 9 + cc) * 4);
                /* a flat-shaded quad keeps its shade in its entry, not its corners */
                int qc = cc < 8 ? cc : 7;
                ra = (ra & 0xFFFFu) | (uint32_t)corner_shade(patch, r, qc, ra >> 16) << 16;
                rb = (rb & 0xFFFFu) | (uint32_t)corner_shade(patch, r + step - 1, qc, rb >> 16) << 16;
                int16_t ha = (int16_t)(ra & 0xFFFFu);
                int16_t hb = (int16_t)(rb & 0xFFFFu);
                uint32_t uva = (((sy + (unsigned)r) << 4) << 16) | ((sx + (unsigned)cc) << 4);
                uint32_t uvb = (((sy + (unsigned)(r + step)) << 4) << 16) | ((sx + (unsigned)cc) << 4);
                o[0] = PACK(FIFO_COLOR, FIFO_TEX_COORD, FIFO_VERTEX10, FIFO_COLOR);
                o[1] = vertex_colour(ra >> 16);
                o[2] = uva;
                o[3] = vtx10((cc - 4) << 6, ((int32_t)ha - y_mid) >> y_sh, (r - 4) << 6);
                o[4] = vertex_colour(rb >> 16);
                o[5] = PACK(FIFO_TEX_COORD, FIFO_VERTEX10, 0, 0);
                o[6] = uvb;
                o[7] = vtx10((cc - 4) << 6, ((int32_t)hb - y_mid) >> y_sh, (r + step - 4) << 6);
                o += 8;
            }
            polys++;
        }
        if (in_strip && o < end)
            *o++ = PACK(FIFO_END, 0, 0, 0);
    }
full:
    *out_polys = (uint16_t)polys;
    return (unsigned)(o - dst);
}

/* Bake LOD4: 1 untextured Gouraud-shaded quad covering a 2x2-patch node. */
static void bake_lod4_node(const struct land *land, struct qt_node *node)
{
    int16_t c_idx[4];
    for (int i = 0; i < 4; i++) {
        int16_t ch = node->child[i];
        c_idx[i] = (ch >= 0) ? qt[0][ch].patch_idx : -1;
    }
    /* Child order: 0=(r0,c0), 1=(r0,c0+1), 2=(r0+1,c0), 3=(r0+1,c0+1).
     * Quad corners: v0=(r+2,c0) [ch2 (8,0)], v1=(r+2,c+2) [ch3 (8,8)],
     *               v2=(r0,c+2) [ch1 (0,8)], v3=(r0,c0)   [ch0 (0,0)]. */
    const int ch_map[4] = { 2, 3, 1, 0 };
    const int vr_map[4] = { 8, 8, 0, 0 };
    const int vc_map[4] = { 0, 8, 8, 0 };
    const int lx_map[4] = { -4, 4, 4, -4 };
    const int lz_map[4] = { 4, 4, -4, -4 };

    for (int k = 0; k < 4; k++)
        if (c_idx[k] < 0 || !patches[c_idx[k]].full)
            return;             /* only whole land: no sheet over a gap */
    uint32_t raw[4];
    uint16_t avg[4];
    int valid = 0;
    for (int k = 0; k < 4; k++) {
        int pi = c_idx[ch_map[k]];
        if (pi >= 0) {
            const uint8_t *p = land->grd + patches[pi].grd_off;
            raw[k] = sample_vert(p, vr_map[k], vc_map[k], 4);
            avg[k] = patches[pi].avg_rgb;
            if (raw[k] != 0xFFFFFFFFu)
                valid++;
        } else {
            raw[k] = 0xFFFFFFFFu;
            avg[k] = 0x4210;
        }
    }
    if (valid == 0)
        return;
    /* Fill any missing corner from an adjacent valid corner. */
    for (int k = 0; k < 4; k++) {
        if (raw[k] == 0xFFFFFFFFu) {
            for (int d = 1; d < 4; d++) {
                int j = (k + d) & 3;
                if (raw[j] != 0xFFFFFFFFu) {
                    raw[k] = raw[j];
                    avg[k] = avg[j];
                    break;
                }
            }
        }
    }

    int16_t y_mid = (int16_t)(((int32_t)node->y_min + (int32_t)node->y_max) >> 1);
    uint8_t y_sh = calc_y_shift(node->y_min, node->y_max);
    int sh = 1 + y_sh + (stage_double_size ? 1 : 0);

    if (!dl_grow(16))
        return;
    uint32_t *o = dl_pool + dl_used;
    node->lod4_off = dl_used;
    node->lod4_ymid = y_mid;
    node->lod4_yshift = y_sh;

    uint32_t col[4], pos[4];
    for (int k = 0; k < 4; k++) {
        col[k] = mul_rgb555(avg[k], raw[k] >> 16);
        int16_t h = (int16_t)(raw[k] & 0xFFFFu);
        pos[k] = vtx10(lx_map[k] << 6, ((int32_t)h - y_mid) >> sh, lz_map[k] << 6);
    }
    o[0] = PACK(FIFO_BEGIN, FIFO_COLOR, FIFO_VERTEX10, FIFO_COLOR);
    o[1] = GL_QUADS; o[2] = col[0]; o[3] = pos[0]; o[4] = col[1];
    o[5] = PACK(FIFO_VERTEX10, FIFO_COLOR, FIFO_VERTEX10, FIFO_COLOR);
    o[6] = pos[1]; o[7] = col[2]; o[8] = pos[2]; o[9] = col[3];
    o[10] = PACK(FIFO_VERTEX10, FIFO_END, 0, 0);
    o[11] = pos[3];
    node->lod4_words = 12;
    dl_used += 12;
}

/* Recursively build the quadtree for grid `g` over [r0..r0+size) x [c0..c0+size). */
static int16_t build_qt(const struct land *land, unsigned g, int r0, int c0, int size,
                        const int16_t *grid_map, unsigned rows, unsigned cols)
{
    if ((unsigned)r0 >= rows || (unsigned)c0 >= cols)
        return -1;
    if (qt_count[g] >= MAX_QT_NODES)
        return -1;

    if (size == 1) {
        int16_t pi = grid_map[(unsigned)r0 * cols + (unsigned)c0];
        if (pi < 0)
            return -1;
        int16_t idx = (int16_t)qt_count[g]++;
        struct qt_node *n = &qt[g][idx];
        memset(n, 0, sizeof *n);
        n->r0 = (int16_t)r0;
        n->c0 = (int16_t)c0;
        n->size = 1;
        n->y_min = patches[pi].y_min;
        n->y_max = patches[pi].y_max;
        n->child[0] = n->child[1] = n->child[2] = n->child[3] = -1;
        n->patch_idx = pi;
        return idx;
    }

    int half = size >> 1;
    int16_t ch[4];
    ch[0] = build_qt(land, g, r0,        c0,        half, grid_map, rows, cols);
    ch[1] = build_qt(land, g, r0,        c0 + half, half, grid_map, rows, cols);
    ch[2] = build_qt(land, g, r0 + half, c0,        half, grid_map, rows, cols);
    ch[3] = build_qt(land, g, r0 + half, c0 + half, half, grid_map, rows, cols);
    if (ch[0] < 0 && ch[1] < 0 && ch[2] < 0 && ch[3] < 0)
        return -1;

    int16_t idx = (int16_t)qt_count[g]++;
    struct qt_node *n = &qt[g][idx];
    memset(n, 0, sizeof *n);
    n->r0 = (int16_t)r0;
    n->c0 = (int16_t)c0;
    n->size = (int16_t)size;
    n->patch_idx = -1;
    int16_t ymin = 32767, ymax = -32768;
    for (int i = 0; i < 4; i++) {
        n->child[i] = ch[i];
        if (ch[i] >= 0) {
            if (qt[g][ch[i]].y_min < ymin) ymin = qt[g][ch[i]].y_min;
            if (qt[g][ch[i]].y_max > ymax) ymax = qt[g][ch[i]].y_max;
        }
    }
    n->y_min = ymin;
    n->y_max = ymax;
    if (g == 0 && size == 2)
        bake_lod4_node(land, n);
    return idx;
}

static void bake_all_lods_for_patch(const struct land *land, struct gx_patch *gp)
{
    static uint32_t tmp[1400];
    const int steps[4] = { 1, 2, 4, 8 };
    for (int l = 0; l < 4; l++) {
        if (gp->grid == 1 && l == 3) {
            gp->lod_off[3] = 0;
            gp->lod_words[3] = 0;
            gp->lod_polys[3] = 0;
            continue;
        }
        unsigned w = (l == 0) ? bake_lod0(land, gp, tmp, 1400, &gp->lod_polys[0], NULL)
                              : bake_lod_strip(land, gp, steps[l], tmp, 1400, &gp->lod_polys[l]);
        if (w && dl_grow(w)) {
            gp->lod_off[l] = dl_used;
            gp->lod_words[l] = (uint16_t)w;
            memcpy(dl_pool + dl_used, tmp, w * 4);
            dl_used += w;
        } else {
            gp->lod_off[l] = 0;
            gp->lod_words[l] = 0;
        }
    }
}

void terrain_gx_free(void)
{
    free(patches); patches = NULL;
    free(qt[0]); qt[0] = NULL;
    free(qt[1]); qt[1] = NULL;
    free(dl_pool); dl_pool = NULL;
    free(tile_avg_rgb); tile_avg_rgb = NULL;
    free(tile_pal_idx); tile_pal_idx = NULL;
    n_patches = 0;
    qt_count[0] = qt_count[1] = 0;
    qt_root[0] = qt_root[1] = -1;
    dl_cap = dl_used = 0;
    atlas_ready = false;
    gx_ready = false;
}

bool terrain_gx_init(struct terrain_state *st, const struct land *land,
                     uint16_t fog_r, uint16_t fog_g, uint16_t fog_b)
{
    terrain_gx_free();
    stage_id = st->stage;
    stage_double_size = st->double_size;
    stage_cmdsize = st->cmdsize;
    stage_cmdpmod = st->cmdpmod;

    patches = calloc(MAX_PATCHES, sizeof *patches);
    qt[0] = calloc(MAX_QT_NODES, sizeof *qt[0]);
    qt[1] = calloc(MAX_QT_NODES, sizeof *qt[1]);
    if (!patches || !qt[0] || !qt[1]) {
        terrain_gx_free();
        return false;
    }

    int16_t *grid_map[2] = { NULL, NULL };
    unsigned atlas_next = 0;

    for (unsigned g = 0; g < 2; g++) {
        const struct land_grid *gr = &land->grid[g];
        if (!gr->cols || !gr->rows)
            continue;
        grid_map[g] = malloc((size_t)gr->rows * gr->cols * sizeof(int16_t));
        if (!grid_map[g]) {
            free(grid_map[0]); free(grid_map[1]);
            terrain_gx_free();
            return false;
        }
        for (unsigned r = 0; r < gr->rows; r++) {
            for (unsigned c = 0; c < gr->cols; c++) {
                uint32_t ptr = be32(gr->cells + (r * gr->cols + c) * 4);
                if (ptr == 0 || (ptr & 0x80000000u) || n_patches >= MAX_PATCHES) {
                    grid_map[g][r * gr->cols + c] = -1;
                    continue;
                }
                uint32_t off = ptr - GRD_LOAD_ADDR;
                if (off + 0x24C > land->grd_size) {
                    grid_map[g][r * gr->cols + c] = -1;
                    continue;
                }
                const uint8_t *p = land->grd + off;
                int16_t pi = (int16_t)n_patches++;
                struct gx_patch *gp = &patches[pi];
                gp->grd_off = off;
                gp->hash = patch_hash(p);
                gp->row = (int16_t)r;
                gp->col = (int16_t)c;
                gp->y_min = (int16_t)be16(p + 4);
                gp->y_max = (int16_t)be16(p + 6);
                gp->y_mid = (int16_t)(((int32_t)gp->y_min + (int32_t)gp->y_max) >> 1);
                gp->y_shift = calc_y_shift(gp->y_min, gp->y_max);
                gp->grid = (uint8_t)g;
                gp->full = true;
                for (int q = 0; q < 64 && gp->full; q++)
                    gp->full = quad_present(p, q >> 3, q & 7);
                gp->atlas_slot = (uint16_t)(atlas_next < ATLAS_SLOTS ? atlas_next++ : 0);
                gp->alt_idx = -1;
                grid_map[g][r * gr->cols + c] = pi;

                /* Snow: pre-register alternate patch so hook_snow is a 0-cycle swap. */
                if (st->stage == 2) {
                    uint32_t alt = be32(p);
                    if (alt == 0xFFFFFFFFu) {
                        gp->alt_idx = -2;   /* hidden */
                    } else if (alt != 0 && !(alt & 0x80000000u) && n_patches < MAX_PATCHES) {
                        uint32_t aoff = alt - GRD_LOAD_ADDR;
                        if (aoff + 0x24C <= land->grd_size) {
                            const uint8_t *ap = land->grd + aoff;
                            int16_t api = (int16_t)n_patches++;
                            struct gx_patch *agp = &patches[api];
                            *agp = *gp;
                            agp->grd_off = aoff;
                            agp->hash = patch_hash(ap);
                            agp->y_min = (int16_t)be16(ap + 4);
                            agp->y_max = (int16_t)be16(ap + 6);
                            agp->y_mid = (int16_t)(((int32_t)agp->y_min + (int32_t)agp->y_max) >> 1);
                            agp->y_shift = calc_y_shift(agp->y_min, agp->y_max);
                            agp->atlas_slot = (uint16_t)(atlas_next < ATLAS_SLOTS ? atlas_next++ : 0);
                            agp->alt_idx = -1;
                            agp->full = true;
                            for (int q = 0; q < 64 && agp->full; q++)
                                agp->full = quad_present(ap, q >> 3, q & 7);
                            gp->alt_idx = api;
                        }
                    }
                }
            }
        }
    }

    build_atlas(land);

    for (unsigned i = 0; i < n_patches; i++)
        bake_all_lods_for_patch(land, &patches[i]);

    for (unsigned g = 0; g < 2; g++) {
        const struct land_grid *gr = &land->grid[g];
        if (!gr->cols || !gr->rows || !grid_map[g])
            continue;
        int sz = 1;
        while (sz < (int)gr->rows || sz < (int)gr->cols)
            sz <<= 1;
        qt_root[g] = build_qt(land, g, 0, 0, sz, grid_map[g], gr->rows, gr->cols);
        free(grid_map[g]);
    }

    /* A haze towards the stage's fog colour, at most half, over distance:
     * the land stays there to the stage's edge. */
    glEnable(GL_FOG);
    glFogColor(fog_r & 31, (fog_g >> 5) & 31, (fog_b >> 10) & 31, 31);
    fog_far = 0;
    set_bands();

    gx_ready = true;
    plat_log("terrain_gx: %u patches, %u KB DL, atlas %s\n",
             n_patches, (unsigned)((dl_used * 4) >> 10), atlas_ready ? "ok" : "off");
    return true;
}

/* Camera basis in 16.16 fixed point for division-free quadtree frustum culling. */
struct cull_ctx {
    int32_t cam_x, cam_y, cam_z;     /* world units (whole, not 16.16) */
    int32_t r00, r02;                /* row 0 (vx): r01 = 0 */
    int32_t r10, r11, r12;           /* row 1 (yr) */
    int32_t r20, r21, r22;           /* row 2 (zr) */
    int32_t ar00, ar02;
    int32_t ar10, ar11, ar12;
    int32_t ar20, ar21, ar22;
    int32_t patch_units;
    bool snow_alt;
};

/* The whole stage is drawn every frame: nothing is culled by distance, only
 * made coarser. The DS keeps 6144 vertices a frame and drops what comes after
 * (the bodies, drawn last, among it), so the levels of detail follow what the
 * last picture stored. Near the limit the middle bands narrow first (`mid`,
 * 0..256: at 0 land past full detail is at once the coarsest), and only then
 * does full detail (at most LOD0_DIST) give way; with room, full detail grows
 * back first. Past the bands, 2x2 patches are one quad, to the stage's edge. */
#define VERTS_HIGH 5200
#define VERTS_LOW  4400
static int32_t lod0_dist = LOD0_DIST, mid = 256;
static int32_t lod1_dist, lod2_dist, lod3_dist;

static void set_bands(void)
{
    lod1_dist = lod0_dist + ((LOD1_DIST - LOD0_DIST) * mid >> 8);
    lod2_dist = lod1_dist + ((LOD2_DIST - LOD1_DIST) * mid >> 8);
    lod3_dist = lod2_dist + ((LOD3_DIST - LOD2_DIST) * mid >> 8);
}

unsigned terrain_gx_lod0_dist(void)
{
    return (unsigned)lod0_dist;
}

unsigned terrain_gx_far_dist(void)
{
    return (unsigned)mid;
}

void terrain_gx_feedback(unsigned vertices)
{
    if (vertices > VERTS_HIGH) {
        if (mid > 0)
            mid = mid > 32 ? mid - 32 : 0;
        else if (lod0_dist > 512)
            lod0_dist -= lod0_dist / 8;
    } else if (vertices < VERTS_LOW) {
        if (lod0_dist < LOD0_DIST)
            lod0_dist += 16;
        else if (mid < 256)
            mid += 8;
    }
    if (lod0_dist < 512)
        lod0_dist = 512;
    if (lod0_dist > LOD0_DIST)
        lod0_dist = LOD0_DIST;
    set_bands();
}

/* The 15-bit depth the fog reads for a point `dist` world units in front:
 * the projection (terrain_gx_draw) gives z/w = 4104/4096 - 4100/(4096 z) for
 * z in GX units (32 world units, 64 on Reala), and depth = 0x3FFF + 0x4000 z/w.
 * And back. */
static int32_t fog_depth(int32_t dist)
{
    int64_t z = (int64_t)dist * 4096 / (stage_double_size ? 64 : 32);   /* fx12 GX */
    if (z < 4096)
        z = 4096;
    return 0x3FFF + (int32_t)(((4104 * z - 4100 * 4096) * 0x4000) / (4096 * z));
}

static int32_t fog_dist(int32_t depth)
{
    int32_t den = 16416 - (depth - 0x3FFF);
    if (den <= 0)
        return INT32_MAX;
    return (int32_t)((int64_t)16400 * (stage_double_size ? 64 : 32) / den);
}

/* Haze from 3/8 of `far`, none, to `far`, half; the same past it. */
static void set_fog(int32_t far)
{
    if (far == fog_far)
        return;
    fog_far = far;
    int32_t start = far * 3 / 8, d0 = fog_depth(start), d1 = fog_depth(far);
    int shift = 10;
    while (shift > 0 && (0x400 >> shift) * 31 < d1 - d0)
        shift--;
    glFogShift(shift);
    glFogOffset(d0);
    for (int i = 0; i < 32; i++) {
        int32_t dist = fog_dist(d0 + i * (0x400 >> shift));
        int32_t f = dist >= far ? 64 : dist <= start ? 0 : (int32_t)((int64_t)(dist - start) * 64 / (far - start));
        glFogDensity(i, f);
    }
}

static int16_t vis_lod[2][4][MAX_VIS_PER_LOD];
static unsigned vis_n[2][4];
static int16_t vis_lod4[MAX_VIS_PER_LOD];
static int16_t vis_near[2][MAX_VIS_PER_LOD];   /* LOD0 patches with a corner close to the camera */
static unsigned vis_near_n[2];
static unsigned vis_lod4_n;

static inline int32_t iabs32(int32_t x) { return x < 0 ? -x : x; }

/* Fixed-point dot (16.16 basis * integer world units -> integer world units). */
static inline int32_t dot16(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * (int64_t)b) >> 16);
}

static PORT_HOT void cull_qt(const struct cull_ctx *cc, unsigned g, int16_t ni)
{
    if (ni < 0)
        return;
    const struct qt_node *n = &qt[g][ni];

    int32_t half_xz = (n->size * cc->patch_units) >> 1;
    int32_t wx = n->c0 * cc->patch_units + half_xz - cc->cam_x;
    int32_t wz = n->r0 * cc->patch_units + half_xz - cc->cam_z;
    int32_t y_lo = n->y_min >> 2;
    int32_t y_hi = n->y_max >> 2;
    int32_t half_y = ((y_hi - y_lo) >> 1) + 4;
    int32_t wy = ((y_lo + y_hi) >> 1) - cc->cam_y;

    /* Camera-space AABB centre and conservative extents (no divisions!). */
    int32_t cz = dot16(cc->r20, wx) + dot16(cc->r21, wy) + dot16(cc->r22, wz);
    int32_t ez = dot16(cc->ar20, half_xz) + dot16(cc->ar21, half_y) + dot16(cc->ar22, half_xz);
    int32_t max_z = cz + ez;
    if (max_z < 16)
        return;   /* entirely behind near plane */

    int32_t cx = dot16(cc->r00, wx) + dot16(cc->r02, wz);
    int32_t ex = dot16(cc->ar00, half_xz) + dot16(cc->ar02, half_xz);
    /* Horizontal frustum: |vx| <= zr * 176/256 */
    if (iabs32(cx) - ex > ((max_z * 176) >> 8) + 8)
        return;

    int32_t cy = dot16(cc->r10, wx) + dot16(cc->r11, wy) + dot16(cc->r12, wz);
    int32_t ey = dot16(cc->ar10, half_xz) + dot16(cc->ar11, half_y) + dot16(cc->ar12, half_xz);
    /* Vertical frustum: |yr| <= zr * 112/224 = zr / 2 */
    if (iabs32(cy) - ey > (max_z >> 1) + 8)
        return;

    int32_t min_z = cz - ez;

    if (!(TGX_DEBUG & 2) && g == 0 && n->size == 2 && min_z >= lod3_dist && n->lod4_words) {
        if (vis_lod4_n < MAX_VIS_PER_LOD)
            vis_lod4[vis_lod4_n++] = ni;
        return;
    }

    if (n->size == 1) {
        int16_t pi = n->patch_idx;
        if (cc->snow_alt) {
            int16_t alt = patches[pi].alt_idx;
            if (alt == -2)
                return;
            if (alt >= 0)
                pi = alt;
        }
        int lod;
        if (TGX_DEBUG & 2) {
            if (min_z >= 1008)
                return;
            lod = 0;
        } else if (min_z < lod0_dist)      lod = 0;
        else if (min_z < lod1_dist) lod = 1;
        else if (min_z < lod2_dist) lod = 2;
        else                        lod = 3;
        /* a partly empty patch keeps the level that still draws its cells */
        if (!patches[pi].full && lod > 1)
            lod = 1;
        if (lod == 0 && min_z <= 16) {
            if (vis_near_n[g] < MAX_VIS_PER_LOD)
                vis_near[g][vis_near_n[g]++] = pi;
            return;
        }
        if (vis_n[g][lod] < MAX_VIS_PER_LOD)
            vis_lod[g][lod][vis_n[g][lod]++] = pi;
        return;
    }

    for (int i = 0; i < 4; i++) {
        if (n->child[i] >= 0)
            cull_qt(cc, g, n->child[i]);
    }
}

/* Emit MTX_RESTORE(0) + MTX_TRANS(dx, dy, dz) [+ MTX_SCALE] for one patch. */
static PORT_HOT void emit_patch_xform(int32_t dx_fx12, int32_t dy_fx12, int32_t dz_fx12,
                                      uint8_t y_shift, int xz_scale_shift)
{
    uint32_t *o = vdp1_gx_reserve(10);
    if (!o)
        return;
    if (y_shift == 0 && xz_scale_shift == 0) {
        o[0] = PACK(FIFO_MTX_RESTORE, FIFO_MTX_TRANS, 0, 0);
        o[1] = 0;
        o[2] = (uint32_t)dx_fx12;
        o[3] = (uint32_t)dy_fx12;
        o[4] = (uint32_t)dz_fx12;
        vdp1_gx_commit(o + 5);
    } else {
        o[0] = PACK(FIFO_MTX_RESTORE, FIFO_MTX_TRANS, FIFO_MTX_SCALE, 0);
        o[1] = 0;
        o[2] = (uint32_t)dx_fx12;
        o[3] = (uint32_t)dy_fx12;
        o[4] = (uint32_t)dz_fx12;
        o[5] = 4096u << xz_scale_shift;
        o[6] = 4096u << y_shift;
        o[7] = 4096u << xz_scale_shift;
        vdp1_gx_commit(o + 8);
    }
}

/* Re-bake a deformed patch into the per-frame dyn_buf if its vertices changed. */
static const uint32_t *get_patch_dl(const struct land *land, struct gx_patch *gp,
                                    int lod, bool dynamic_stage, unsigned *out_words)
{
    if (dynamic_stage && lod <= 1) {
        const uint8_t *p = land->grd + gp->grd_off;
        uint32_t h = patch_hash(p);
        if (h != gp->hash) {
            gp->y_min = (int16_t)be16(p + 4);
            gp->y_max = (int16_t)be16(p + 6);
            gp->y_mid = (int16_t)(((int32_t)gp->y_min + (int32_t)gp->y_max) >> 1);
            gp->y_shift = calc_y_shift(gp->y_min, gp->y_max);
            uint16_t polys = 0;
            unsigned avail = DYN_WORDS - dyn_used;
            if (avail > 64) {
                uint32_t *dst = dyn_buf + dyn_used;
                unsigned w = (lod == 0) ? bake_lod0(land, gp, dst, avail, &polys, NULL)
                                        : bake_lod_strip(land, gp, 2, dst, avail, &polys);
                dyn_used += w;
                *out_words = w;
                return dst;
            }
        }
    }
    *out_words = gp->lod_words[lod];
    return dl_pool + gp->lod_off[lod];
}

PORT_HOT void terrain_gx_draw(struct terrain_state *st, struct land *land,
                              const struct terrain_cam *cam,
                              struct terrain_gx_stats *stats)
{
    if (!gx_ready)
        return;

    uint64_t t0 = plat_time_us();
    bool dynamic_stage = terrain_step_hooks(st, land, cam);
    dyn_used = 0;

    /* Camera rotation basis (16.16): exact match to terrain.c. */
    int32_t sin_y = (int32_t)(int16_t)((uint32_t)cam->sin_yaw >> 16) << 2;
    int32_t cos_y = (int32_t)(int16_t)((uint32_t)cam->cos_yaw >> 16) << 2;
    int32_t sin_p = (int32_t)(int16_t)((uint32_t)cam->sin_pitch >> 16) << 2;
    int32_t cos_p = (int32_t)(int16_t)((uint32_t)cam->cos_pitch >> 16) << 2;

    struct cull_ctx cc;
    cc.cam_x = cam->x >> 16;
    cc.cam_y = cam->y >> 16;
    cc.cam_z = cam->z >> 16;
    cc.r00 = cos_y;
    cc.r02 = -sin_y;
    cc.r10 = -(int32_t)(((int64_t)sin_p * sin_y) >> 16);
    cc.r11 = cos_p;
    cc.r12 = -(int32_t)(((int64_t)sin_p * cos_y) >> 16);
    cc.r20 = (int32_t)(((int64_t)cos_p * sin_y) >> 16);
    cc.r21 = sin_p;
    cc.r22 = (int32_t)(((int64_t)cos_p * cos_y) >> 16);
    cc.ar00 = iabs32(cc.r00); cc.ar02 = iabs32(cc.r02);
    cc.ar10 = iabs32(cc.r10); cc.ar11 = iabs32(cc.r11); cc.ar12 = iabs32(cc.r12);
    cc.ar20 = iabs32(cc.r20); cc.ar21 = iabs32(cc.r21); cc.ar22 = iabs32(cc.r22);
    cc.patch_units = stage_double_size ? 512 : 256;
    cc.snow_alt = (stage_id == 2 && (uint32_t)cam->player_y <= 0x0B800000u);

    set_fog(8192);
    memset(vis_n, 0, sizeof vis_n);
    memset(vis_near_n, 0, sizeof vis_near_n);
    vis_lod4_n = 0;
    cull_qt(&cc, 0, qt_root[0]);
    if (!(TGX_DEBUG & 1))
        cull_qt(&cc, 1, qt_root[1]);
    uint64_t t1 = plat_time_us();

    /* Emit 3D perspective projection + camera rotation (stored in slot 0). */
    int32_t focal = cam->focal ? cam->focal : 0x100;
    int32_t sx_scale = (focal << 12) / 176;
    int32_t sy_scale = -((focal * 7) << 12) / 896;
    /* n = 0.5, f = 512.0 GX units: A = 4104, B = -4100 (fx12). */
    uint32_t *o = vdp1_gx_reserve(44);
    if (!o)
        return;
    o[0] = PACK(FIFO_MTX_MODE, FIFO_MTX_LOAD_4x4, FIFO_MTX_MODE, FIFO_MTX_LOAD_4x3);
    o[1] = GL_PROJECTION;
    /* Column-major 4x4 projection matrix: */
    o[2]  = (uint32_t)sx_scale; o[3]  = 0; o[4]  = 0;    o[5]  = 0;
    o[6]  = 0; o[7]  = (uint32_t)sy_scale; o[8]  = 0;    o[9]  = 0;
    o[10] = 0; o[11] = 0;                  o[12] = 4104; o[13] = 4096;
    o[14] = 0; o[15] = 0;                  o[16] = (uint32_t)(-4100); o[17] = 0;
    o[18] = GL_MODELVIEW;
    /* Column-major 4x3 camera rotation matrix (16.16 >> 4 -> fx12): */
    o[19] = (uint32_t)(cc.r00 >> 4); o[20] = (uint32_t)(cc.r10 >> 4); o[21] = (uint32_t)(cc.r20 >> 4);
    o[22] = 0;                       o[23] = (uint32_t)(cc.r11 >> 4); o[24] = (uint32_t)(cc.r21 >> 4);
    o[25] = (uint32_t)(cc.r02 >> 4); o[26] = (uint32_t)(cc.r12 >> 4); o[27] = (uint32_t)(cc.r22 >> 4);
    o[28] = 0;                       o[29] = 0;                       o[30] = 0;
    o[31] = PACK(FIFO_MTX_STORE, 0, 0, 0);
    o[32] = 0;
    vdp1_gx_commit(o + 33);

    /* Convert camera world position to GX fx12 units (1 GX = 32 world, or 64 Reala).
     * 16.16 world >> 9 = 12-bit fractional GX (since 16 - 5 - 12 = -1 -> >> 9). */
    int cam_sh = stage_double_size ? 10 : 9;
    int32_t cam_x_gx = cam->x >> cam_sh;
    int32_t cam_y_gx = cam->y >> cam_sh;
    int32_t cam_z_gx = cam->z >> cam_sh;
    int ymid_sh = stage_double_size ? 4 : 5;   /* stored height (1/4 world) -> fx12 GX */

    unsigned total_polys = 0, total_words = 33;
    const uint32_t grid_cull[2] = {
        POLY_ALPHA(31) | POLY_CULL_FRONT | POLY_FOG,
        POLY_ALPHA(31) | (cc.snow_alt ? POLY_CULL_FRONT : POLY_CULL_BACK) | POLY_FOG,
    };

    /* Pass 1: LOD0 (8x8 full-detail textured patches). */
    for (unsigned g = 0; g < 2; g++) {
        if (!vis_n[g][0] && !vis_near_n[g])
            continue;
        uint32_t *h = vdp1_gx_reserve(2);
        if (h) {
            h[0] = PACK(FIFO_POLY_FORMAT, 0, 0, 0);
            h[1] = grid_cull[g];
            vdp1_gx_commit(h + 2);
            total_words += 2;
        }
        for (unsigned i = 0; i < vis_n[g][0]; i++) {
            struct gx_patch *gp = &patches[vis_lod[g][0][i]];
            unsigned w = 0;
            const uint32_t *dl = get_patch_dl(land, gp, 0, dynamic_stage, &w);
            if (!w)
                continue;
            int32_t px = ((int32_t)gp->col * 8 + 4) * 4096 - cam_x_gx;
            int32_t py = ((int32_t)gp->y_mid << ymid_sh) - cam_y_gx;
            int32_t pz = ((int32_t)gp->row * 8 + 4) * 4096 - cam_z_gx;
            emit_patch_xform(px, py, pz, gp->y_shift, 0);
            vdp1_gx_append(dl, w);
            total_words += w + 8;
            total_polys += gp->lod_polys[0];
        }
        for (unsigned i = 0; i < vis_near_n[g]; i++) {
            struct gx_patch *gp = &patches[vis_near[g][i]];
            const uint8_t *p = land->grd + gp->grd_off;
            struct near_ctx nc;
            int32_t step = cc.patch_units >> 3;
            for (int vr = 0; vr < 9; vr++)
                for (int vc = 0; vc < 9; vc++) {
                    int32_t wx = gp->col * cc.patch_units + vc * step - cc.cam_x;
                    int32_t wz = gp->row * cc.patch_units + vr * step - cc.cam_z;
                    int32_t wy = ((int16_t)(be32(p + 8 + (vr * 9 + vc) * 4) & 0xFFFFu) >> 2) - cc.cam_y;
                    nc.depth[vr * 9 + vc] = dot16(cc.r20, wx) + dot16(cc.r21, wy) + dot16(cc.r22, wz);
                }
            unsigned avail = DYN_WORDS - dyn_used;
            if (avail < 1024)
                break;
            uint16_t polys = 0;
            uint32_t *dst = dyn_buf + dyn_used;
            unsigned w = bake_lod0(land, gp, dst, avail, &polys, &nc);
            dyn_used += w;
            if (!w)
                continue;
            int32_t px = ((int32_t)gp->col * 8 + 4) * 4096 - cam_x_gx;
            int32_t py = ((int32_t)gp->y_mid << ymid_sh) - cam_y_gx;
            int32_t pz = ((int32_t)gp->row * 8 + 4) * 4096 - cam_z_gx;
            emit_patch_xform(px, py, pz, gp->y_shift, 0);
            vdp1_gx_append(dst, w);
            total_words += w + 8;
            total_polys += polys;
        }
    }

    /* Pass 2: LOD1, LOD2, LOD3 (all share ONE single baked atlas bind!). */
    if (atlas_ready && (vis_n[0][1] || vis_n[0][2] || vis_n[0][3] || vis_n[1][1] || vis_n[1][2])) {
        uint32_t *h = vdp1_gx_reserve(3);
        if (h) {
            h[0] = PACK(FIFO_TEX_FORMAT, FIFO_PAL_FORMAT, 0, 0);
            h[1] = atlas_tex_param;
            h[2] = atlas_pal_base;
            vdp1_gx_commit(h + 3);
            total_words += 3;
        }
        for (unsigned g = 0; g < 2; g++) {
            if (!vis_n[g][1] && !vis_n[g][2] && !vis_n[g][3])
                continue;
            uint32_t *pf = vdp1_gx_reserve(2);
            if (pf) {
                pf[0] = PACK(FIFO_POLY_FORMAT, 0, 0, 0);
                pf[1] = grid_cull[g];
                vdp1_gx_commit(pf + 2);
                total_words += 2;
            }
            for (int lod = 1; lod <= 3; lod++) {
                for (unsigned i = 0; i < vis_n[g][lod]; i++) {
                    struct gx_patch *gp = &patches[vis_lod[g][lod][i]];
                    unsigned w = 0;
                    const uint32_t *dl = get_patch_dl(land, gp, lod, dynamic_stage, &w);
                    if (!w)
                        continue;
                    int32_t px = ((int32_t)gp->col * 8 + 4) * 4096 - cam_x_gx;
                    int32_t py = ((int32_t)gp->y_mid << ymid_sh) - cam_y_gx;
                    int32_t pz = ((int32_t)gp->row * 8 + 4) * 4096 - cam_z_gx;
                    emit_patch_xform(px, py, pz, gp->y_shift, 0);
                    vdp1_gx_append(dl, w);
                    total_words += w + 8;
                    total_polys += gp->lod_polys[lod];
                }
            }
        }
    }

    /* Pass 3: LOD4 (2x2 super-patches, untextured Gouraud-shaded). */
    if (vis_lod4_n) {
        uint32_t *h = vdp1_gx_reserve(3);
        if (h) {
            h[0] = PACK(FIFO_POLY_FORMAT, FIFO_TEX_FORMAT, 0, 0);
            h[1] = grid_cull[0];
            h[2] = 0;   /* untextured */
            vdp1_gx_commit(h + 3);
            total_words += 3;
        }
        for (unsigned i = 0; i < vis_lod4_n; i++) {
            const struct qt_node *n = &qt[0][vis_lod4[i]];
            int32_t px = ((int32_t)n->c0 * 8 + 8) * 4096 - cam_x_gx;
            int32_t py = ((int32_t)n->lod4_ymid << ymid_sh) - cam_y_gx;
            int32_t pz = ((int32_t)n->r0 * 8 + 8) * 4096 - cam_z_gx;
            emit_patch_xform(px, py, pz, n->lod4_yshift, 1);   /* 2x X/Z scale */
            vdp1_gx_append(dl_pool + n->lod4_off, n->lod4_words);
            total_words += n->lod4_words + 8;
            total_polys += 1;
        }
    }

    uint64_t t2 = plat_time_us();
    if (stats) {
        for (int l = 0; l < 4; l++)
            stats->patches_lod[l] = vis_n[0][l] + vis_n[1][l];
        stats->patches_lod[4] = vis_lod4_n;
        stats->polys_submitted = total_polys;
        stats->dl_words = total_words;
        stats->cull_us = (unsigned)(t1 - t0);
        stats->submit_us = (unsigned)(t2 - t1);
    }
}
