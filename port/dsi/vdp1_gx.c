#include <nds.h>
#include <string.h>
#include <stdlib.h>

#include "common/be.h"
#include "common/hot.h"
#include "common/landscape.h"
#include "common/terrain.h"
#include "common/tex.h"
#include "flight_view.h"
#include "vdp1_gx.h"

/* Saturn screen: 352x224. In one-player mode vdp1_cmdlist_begin sets the local
 * origin to the top left (D_0601F028 entry 0), so coordinates are screen pixels. */
#define SAT_W 352
#define SAT_H 224

/* The two VDP1 VRAM regions that hold colour tables, mirrored into the DS
 * texture palette bank (64 KB) as they are: 38 KB + 16 KB. */
#define LUT_DYN_START  0x10000
#define LUT_DYN_END    0x19800
#define LUT_LAND_START 0x7A800
#define LUT_LAND_END   0x7E800

/* All twelve chip palettes fit above the two mirrored regions. Selecting
 * a frame changes PLTT_BASE without remapping bank E during rendering. */
#define LUT_CHIP_START ((LUT_DYN_END - LUT_DYN_START) + (LUT_LAND_END - LUT_LAND_START))
#define LUT_LIGHT_START (LUT_CHIP_START + CHIP_PALETTES * 256)
/* The last 16 colours are VDP2's, for the one bank of its colour RAM that sprites use
 * (the score popups' words, in VDP1 colour mode 0). */
#define LUT_BANK_START (65536 - 32)
#define BANK_COLR 0x0010
#define LIGHT_COUNT ((LUT_BANK_START - LUT_LIGHT_START) / 32)
_Static_assert(LIGHT_COUNT > 0 && LIGHT_COUNT <= 255, "invalid palette bank E layout");
static uint8_t highlights[LUT_CHIP_START/32];
static struct tex_gains gains[LIGHT_COUNT];

/* A palette the game changed (tex_set_palette), at all eight fog levels: bank E can be
 * written only while the 3D engine isn't drawing, so the vblank interrupt copies it. */
#define CHANGED_COLOURS (8 * 16)
static uint16_t changed[TEX_CHANGES][CHANGED_COLOURS];
static uint32_t changed_at[TEX_CHANGES]; /* halfwords into bank E */
static volatile unsigned changed_pending; /* how many */
static uint32_t changes_seen;

#define TEX_SLOTS 1024
#define BANK      (128 * 1024)
#define TEX_VRAM  (2 * BANK)    /* banks A and C, texture slots 0 and 1 */

struct tex_slot {
    uint16_t u, v;     /* atlas origin, 12.4 texture coordinates */
    uint32_t key;      /* srca << 16 | size; 0 = empty */
    uint32_t param;    /* TEXIMAGE_PARAM without the transparency bit */
};

static const uint8_t *vram;
static const struct tex_state *textures;
static uint16_t chip_colr;
static struct tex_slot tex[TEX_SLOTS];
static uint32_t tex_used;      /* bytes allocated across A and C */
static unsigned drawn;
static int next_z;             /* each command must be nearer than the last */
static bool fade;
static int fade_from;          /* the Z bucket it starts at */

/* A frame's geometry as a packed command list (GBATEK "DS 3D Geometry
 * Commands"): a word of up to four command ids, then their parameters.
 * vdp1_gx_end hands it to the geometry FIFO by DMA and returns at once; the
 * next frame waits for that DMA before it touches the 3D engine. */
#define LIST_WORDS (48 * 1024)
#define LIST_DMA   0                 /* DMA channel */
static uint32_t list[LIST_WORDS] __attribute__((aligned(32)));
/* What the Saturn draws see-through: with its mesh, which leaves out every other dot, or
 * by the VDP1's half transparency, which works over other sprites but not over the screens
 * behind. The DS blends both half and half ((alpha + 1) / 32), the sky included.
 *
 * Of two pieces of mesh the Saturn shows only the nearer, as both keep the same dots. The
 * DS leaves out a see-through dot over another of the same polygon ID, so all mesh has one
 * ID and is drawn last, nearest first. That needs the frame's quads kept until its end. */
#define HALF_ALPHA 15
#define MESH_ID    1
#define HELD_MAX   512
struct held_quad {
    uint16_t ctrl, pmod, colr, srca, size, grda, z;
    uint16_t meshes;                 /* how many were drawn before it */
    int16_t xy[8];
    const uint16_t *gouraud;
};
static struct held_quad mesh[HELD_MAX], glass[HELD_MAX];
static unsigned n_mesh, n_glass;
static bool releasing;               /* the kept quads are being drawn */

static unsigned missing;
static unsigned dropped;       /* textures that didn't fit */

static int32_t lut_offset(uint16_t colr)
{
    if (colr == BANK_COLR)
        return LUT_BANK_START;
    if ((uint16_t)(colr - chip_colr) < 32u)
        return LUT_CHIP_START + (textures->chip_phase >> 1) * 256 + (colr - chip_colr) * 8;
    uint32_t a = (uint32_t)colr * 8;
    if (a >= LUT_DYN_START && a + 32 <= LUT_DYN_END)
        return (int32_t)(a - LUT_DYN_START);
    if (a >= LUT_LAND_START && a + 32 <= LUT_LAND_END)
        return (int32_t)(a - LUT_LAND_START + (LUT_DYN_END - LUT_DYN_START));
    return -1;
}

static struct tex_slot *find(uint32_t key, bool insert)
{
    unsigned h = (key * 2654435761u) >> 22;   /* 10 bits */
    for (unsigned i = 0; i < TEX_SLOTS; i++) {
        struct tex_slot *s = &tex[(h + i) & (TEX_SLOTS - 1)];
        if (s->key == key || (insert && !s->key))
            return s;
        if (!s->key)
            return NULL;
    }
    return NULL;
}

static unsigned size_code(unsigned n)   /* DS texture sizes: 8 << code */
{
    unsigned c = 0;
    while ((8u << c) < n)
        c++;
    return c;
}

/* Fill the last 7 KiB of E once during stage loading. Prefer low fog
 * levels and share identical CLUT addresses across model descriptors. */
static void upload_highlights(const struct tex_state *t)
{
    unsigned count = 0;
    for (unsigned fog = 0; fog < 8; ++fog) {
        for (unsigned id = 218; id <= t->n_model; ++id) {
            if (id > 306 && id < 369) continue;
            uint16_t colr = t->model[id-1].colr + 4*fog;
            int32_t off = lut_offset(colr);
            if (off < 0 || off >= LUT_CHIP_START || (off & 31) || highlights[off/32]) continue;
            uint16_t lit[16];
            tex_highlight(t->vram + 8u*colr, lit, &gains[count]);
            for (unsigned j = 0; j < 16; ++j)
                VRAM_E[LUT_LIGHT_START/2 + 16*count + j] = lit[j];
            highlights[off/32] = ++count;
            if (count == LIGHT_COUNT) return;
        }
    }
}

static inline uint32_t lit_vertex(const struct tex_gains *gains, uint32_t g)
{
    return gains->channel[0][g & 31] | gains->channel[1][(g >> 5) & 31] << 5
         | gains->channel[2][(g >> 10) & 31] << 10;
}

/* A five-bit channel is at least 20 if bit 4 and either 2 or 3 are set. */
static inline unsigned bright_corner(uint32_t g)
{
    return g & ((g << 1) | (g << 2)) & 0x4210;
}

void vdp1_gx_upload_begin(const struct tex_state *t, int live)
{
    glEnable(GL_BLEND);
    /* Keep the game's colour fog. Fade only alpha into the scrolling sky
     * over the last part of the live view. One table step per Z bucket. */
    fade = live;
    if (fade) {
        enum { steps = FLIGHT_FADE / 8 };
        _Static_assert(steps > 0 && steps < 32, "fade must fit the GX fog table");
        glFogColor(0, 0, 0, 0);
        glFogOffset(0x4000);
        glFogShift(1);
        for (int i = 0; i < 32; i++)
            glFogDensity(i, i < steps ? i * 128 / steps : 127);
        glEnable(GL_FOG | GL_FOG_ONLY_ALPHA);
    } else {
        glDisable(GL_FOG | GL_FOG_ONLY_ALPHA);
    }
    textures = t;
    vram = t->vram;
    chip_colr = t->sprite[CHIP_TEX_ID - 1].colr;
    memset(tex, 0, sizeof tex);
    tex_used = 0;
    dropped = 0;

    changed_pending = 0;
    vramSetBankE(VRAM_E_LCD);
    unsigned n = 0;
    for (uint32_t a = LUT_DYN_START; a < LUT_DYN_END; a += 2)
        VRAM_E[n++] = be16(vram + a) & 0x7FFF;
    for (uint32_t a = LUT_LAND_START; a < LUT_LAND_END; a += 2)
        VRAM_E[n++] = be16(vram + a) & 0x7FFF;
    for (unsigned i = 0; i < CHIP_PALETTES; i++)
        for (unsigned j = 0; j < 256; j += 2)
            VRAM_E[n++] = be16(t->chip_pal[i] + j) & 0x7FFF;
    memset(highlights, 0, sizeof highlights);
    if (live) upload_highlights(t);
    changes_seen = t->palette_changes;
    vramSetBankE(VRAM_E_TEX_PALETTE);
    vramSetBankA(VRAM_A_LCD);
    vramSetBankC(VRAM_C_LCD);
}

void vdp1_gx_upload_bank(const uint8_t *cram)
{
    vramSetBankE(VRAM_E_LCD);
    for (unsigned i = 0; i < 16; i++)
        VRAM_E[LUT_BANK_START / 2 + i] = be16(cram + 2 * (BANK_COLR + i)) & 0x7FFF;
    vramSetBankE(VRAM_E_TEX_PALETTE);
}

/* Queue distinct pixel rectangles. Palettes and horizontal/vertical flips
 * belong to commands, so those variations can share the same rectangle. */
void vdp1_gx_upload_texture(uint16_t srca, uint16_t size, uint16_t pmod)
{
    unsigned w = (size >> 8 & 0x3F) * 8, h = size & 0xFF;
    if (((pmod >> 3) & 7) != 1 || !w || !h) return;
    uint32_t key = (uint32_t)srca << 16 | size;
    struct tex_slot *s = find(key, true);
    if (!s || (uint32_t)srca * 8 + w*h/2 > VDP1_VRAM_SIZE) {
        dropped++;
        return;
    }
    s->key = key;
}

/* A stage is loaded between frames. Assemble a page in RAM so neighbouring
 * cells can share a byte even though VRAM only accepts halfword writes.
 * Repeat the far edges for samples right on the boundary of a quad. */
static uint16_t page[BANK/2];

static void put_rect(struct tex_slot *s, unsigned stride, unsigned u, unsigned v)
{
    unsigned w = ((s->key >> 8) & 63) * 8, h = s->key & 255;
    const uint8_t *pixels = vram + (s->key >> 16) * 8;
    s->u = u << 4;
    s->v = v << 4;
    for (unsigned y = 0; y <= h; ++y) {
        const uint8_t *row = pixels + (y < h ? y : h-1) * (w/2);
        unsigned at = (v+y)*stride + u;
        for (unsigned x = 0; x <= w; ++x, ++at) {
            unsigned k = x < w ? x : w-1;
            unsigned texel = (row[k/2] >> ((k & 1) ? 0 : 4)) & 15;
            page[at/4] |= texel << (4*(at & 3));
        }
    }
}

static int tallest_first(const void *a, const void *b)
{
    const struct tex_slot *x = *(struct tex_slot *const *)a;
    const struct tex_slot *y = *(struct tex_slot *const *)b;
    int dh = (int)(y->key & 255) - (int)(x->key & 255);
    return dh ? dh : (int)(y->key & 0x3f00) - (int)(x->key & 0x3f00);
}

static unsigned pixel_bytes(const struct tex_slot *s)
{
    return ((s->key >> 8) & 63) * 8 * (s->key & 255) / 2;
}

/* The game's lists hold many pictures more than once. Takes those out of the sorted
 * list, noting which one each repeats, and returns how many are left. */
static struct tex_slot *repeats[TEX_SLOTS];

static unsigned drop_repeats(struct tex_slot **list, unsigned count)
{
    unsigned kept = 0;
    memset(repeats, 0, sizeof repeats);
    for (unsigned i = 0; i < count; i++) {
        struct tex_slot *s = list[i];
        const uint8_t *pixels = vram + (s->key >> 16) * 8;
        for (unsigned j = kept; j-- && (list[j]->key & 0xffff) == (s->key & 0xffff);)
            if (!memcmp(vram + (list[j]->key >> 16) * 8, pixels, pixel_bytes(s))) {
                repeats[s - tex] = list[j];
                break;
            }
        if (!repeats[s - tex])
            list[kept++] = s;
    }
    return kept;
}

/* Leave the land pages in bank A. Fit the tallest remaining sprites and
 * model textures in bank C first, then use the rest of A. The skyline
 * records the first available pixel in each column of the current page;
 * what it covers up goes to the smaller rectangles after it. */
struct hole { uint16_t u, v, w, h; };
static struct hole holes[64];
static unsigned n_holes;

static void add_hole(unsigned u, unsigned v, unsigned w, unsigned h)
{
    if (w > 8 && h > 8 && n_holes < sizeof holes / sizeof holes[0])
        holes[n_holes++] = (struct hole){ (uint16_t)u, (uint16_t)v, (uint16_t)w, (uint16_t)h };
}

/* Takes w by h from the smallest hole it fits in. */
static bool use_hole(unsigned w, unsigned h, unsigned *u, unsigned *v)
{
    struct hole *best = NULL;
    for (struct hole *o = holes; o < holes + n_holes; o++)
        if (o->w >= w && o->h >= h && (!best || o->w * o->h < best->w * best->h))
            best = o;
    if (!best)
        return false;
    struct hole o = *best;
    *best = holes[--n_holes];
    *u = o.u;
    *v = o.v;
    add_hole(o.u + w, o.v, o.w - w, o.h);
    add_hole(o.u, o.v + h, w, o.h - h);
    return true;
}

static void pack_objects(void)
{
    static struct tex_slot *pending[TEX_SLOTS];
    unsigned count = 0;
    for (unsigned k = 0; k < TEX_SLOTS; ++k)
        if (tex[k].key && !tex[k].param) pending[count++] = &tex[k];
    qsort(pending, count, sizeof(*pending), tallest_first);
    count = drop_repeats(pending, count);
    unsigned offset = tex_used;
    for (unsigned i = 0; count && i < 3; ++i) {
        unsigned width = 512 >> i, height = i ? 256 : 512;
        unsigned bytes = width * height / 2;
        if (i && offset + bytes > BANK) continue;
        unsigned base = i ? offset : BANK;
        uint32_t param = (base >> 3) | size_code(width) << 20 | size_code(height) << 23 | 3u << 26;
        uint16_t skyline[512] = {0};
        unsigned left = 0;
        n_holes = 0;
        memset(page, 0, bytes);
        for (unsigned j = 0; j < count; ++j) {
            struct tex_slot *s = pending[j];
            unsigned w = ((s->key >> 8) & 63)*8 + 1, h = (s->key & 255) + 1;
            unsigned u = 0, v = height;
            if (use_hole(w, h, &u, &v)) {
                s->param = param;
                put_rect(s, width, u, v);
                continue;
            }
            for (unsigned x = 0; x+w <= width;) {
                /* No span starting before or at the tallest column can
                 * improve on this one. Skip directly past that column. */
                unsigned peak = x;
                for (unsigned k = x+1; k < x+w; ++k)
                    if (skyline[k] >= skyline[peak]) peak = k;
                if (skyline[peak] < v) {
                    u = x;
                    v = skyline[peak];
                    if (!v) break;
                }
                x = peak + 1;
            }
            if (v+h > height) {
                pending[left++] = s;
                continue;
            }
            s->param = param;
            put_rect(s, width, u, v);
            for (unsigned k = u, end; k < u+w; k = end) {
                for (end = k+1; end < u+w && skyline[end] == skyline[k]; ) ++end;
                add_hole(k, skyline[k], end-k, v-skyline[k]);
            }
            for (unsigned k = u; k < u+w; ++k) skyline[k] = v+h;
        }
        if (left < count) {
            memcpy(i ? (uint8_t *)VRAM_A + offset : (uint8_t *)VRAM_C, page, bytes);
            if (i) offset += bytes;
            tex_used += bytes;
        }
        count = left;
    }
    dropped += count;
    for (unsigned k = 0; k < TEX_SLOTS; ++k)
        if (repeats[k]) {
            tex[k].param = repeats[k]->param;
            tex[k].u = repeats[k]->u;
            tex[k].v = repeats[k]->v;
        }
}

/* The terrain's 24x24 tiles need a repeated edge on the right and below.
 * Fit 25 such cells in 128x128 instead of allocating 32x32 for every tile.
 * Build one page in RAM since odd cell origins split a byte between tiles
 * and VRAM requires at least halfword writes. */
void vdp1_gx_upload_land(const struct land *land, uint16_t size, uint16_t pmod)
{
    enum { SIDE = 128, PITCH = LAND_TILE_SIZE + 1, COLS = SIDE / PITCH,
           CELLS = COLS * COLS, BYTES = SIDE * SIDE / 2 };
    unsigned cell = 0;
    for (unsigned i = 0; i < land->n_entries; ++i) {
        uint16_t srca = be16(land->grd + 16 + 4*i + 2);
        if (size != 0x0318 || ((pmod >> 3) & 7) != 1) {
            vdp1_gx_upload_texture(srca, size, pmod);
            continue;
        }
        uint32_t key = (uint32_t)srca << 16 | size;
        struct tex_slot *s = find(key, true);
        if (!s || tex_used + BYTES > BANK || (uint32_t)srca*8 + LAND_TILE_BYTES > VDP1_VRAM_SIZE) {
            ++dropped;
            continue;
        }
        if (s->key) continue;    /* multiple palettes can use one tile */
        if (!cell) memset(page, 0, BYTES);
        unsigned u = cell % COLS * PITCH, v = cell / COLS * PITCH;
        s->key = key;
        s->param = tex_used >> 3 | 4u << 20 | 4u << 23 | 3u << 26;
        put_rect(s, SIDE, u, v);
        if (++cell == CELLS) {
            memcpy((uint8_t *)VRAM_A + tex_used, page, BYTES);
            tex_used += BYTES;
            cell = 0;
        }
    }
    if (cell) {
        memcpy((uint8_t *)VRAM_A + tex_used, page, BYTES);
        tex_used += BYTES;
    }
}

void vdp1_gx_upload_end(void)
{
    pack_objects();
    vramSetBankA(VRAM_A_TEXTURE_SLOT0);
    vramSetBankC(VRAM_C_TEXTURE_SLOT1);
}

void vdp1_gx_wait(void)
{
    while (DMA_CR(LIST_DMA) & DMA_BUSY)
        ;
}

/* The list being written: whole words in order, each header word followed
 * by its commands' parameters. */
static uint32_t *wp;
static uint32_t cur_tex, cur_pal;     /* TEXIMAGE_PARAM, PLTT_BASE in force */

#define PACK(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)

void vdp1_gx_begin(void)
{
    vdp1_gx_wait();
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrthof32(0, SAT_W, SAT_H, 0, -4096, 4096);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE | (fade ? POLY_FOG : 0));
    drawn = 0;
    next_z = fade ? -4095 : 0;
    fade_from = (flight_far - FLIGHT_FADE) / 8;
    missing = 0;
    n_mesh = n_glass = 0;
    wp = list;
    /* Every command is a quad: one vertex list holds the frame. The texture
     * in force is latched by each polygon as its last vertex arrives, so it
     * may change between quads. */
    *wp++ = PACK(FIFO_BEGIN, FIFO_TEX_FORMAT, 0, 0);
    *wp++ = GL_QUADS;
    *wp++ = cur_tex = 0;
    cur_pal = ~0u;
}

/* VDP1 Gouraud adds (colour - 16) to each channel, saturated: add_sat[c + g]. */
static const uint8_t add_sat[64] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
    16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
    31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31,
};

/* Double all three RGB555 channels together. Expand each high bit to
 * five ones to saturate channels >= 16 without three table reads. */
static inline uint32_t vertex_colour(uint32_t g)
{
    return ((g & 0x3DEFu) << 1) | ((g & 0x4210u) >> 4) * 31u;
}

static inline uint32_t gouraud_add(uint32_t colr, uint32_t g)
{
    return add_sat[(colr & 31) + (g & 31)] | (uint32_t)add_sat[(colr >> 5 & 31) + (g >> 5 & 31)] << 5
         | (uint32_t)add_sat[(colr >> 10 & 31) + (g >> 10 & 31)] << 10;
}

static inline uint32_t xy_word(int16_t x, int16_t y)
{
    return (uint32_t)(uint16_t)y << 16 | (uint16_t)x;
}

static inline bool is_mesh(uint16_t pmod)
{
    return pmod & 0x100;
}

static inline bool is_half_transparent(uint16_t pmod)
{
    return (pmod & 3) == 3;
}

/* Whether the quad is kept for later; if there is no room it is drawn now, solid. */
static bool hold(uint16_t ctrl, uint16_t pmod, uint16_t colr, uint16_t srca, uint16_t size,
                 const int16_t *xy, const uint16_t *gouraud, uint16_t grda, uint16_t z)
{
    unsigned *n = is_mesh(pmod) ? &n_mesh : &n_glass;
    if (*n == HELD_MAX)
        return false;
    struct held_quad *q = &(is_mesh(pmod) ? mesh : glass)[(*n)++];
    *q = (struct held_quad){ .ctrl = ctrl, .pmod = pmod, .colr = colr, .srca = srca, .size = size,
                             .grda = grda, .z = z, .meshes = (uint16_t)n_mesh, .gouraud = gouraud };
    memcpy(q->xy, xy, sizeof q->xy);
    return true;
}

/* One VDP1 quad: ctrl, pmod, colr, srca, size and the corners A-D (xy[8]),
 * its Gouraud colours g (or NULL to read CMDGRDA, at grda). */
static PORT_HOT void quad(uint16_t ctrl, uint16_t pmod, uint16_t colr, uint16_t srca, uint16_t size,
                          const int16_t *xy, const uint16_t *gouraud, uint16_t grda, int bucket,
                          uint16_t held_z)
{
    unsigned kind = ctrl & 0xF;
    if (kind != 2 && kind != 4)            /* distorted sprites and polygons so far */
        return;
    /* Ortho maps Z=0 to 0x4000 and each -128 to another 512 depth
     * units. Space out distant buckets for fog, retaining painter order
     * even within a bucket. Near quads need only a one-unit increment. */
    if (fade && !releasing) {
        int z = bucket > fade_from ? (fade_from - bucket) * 128 : 0;
        if (z > next_z) next_z = z;
    }
    uint16_t depth = releasing ? held_z : (uint16_t)next_z++;
    if ((is_mesh(pmod) || is_half_transparent(pmod)) && !releasing &&
        hold(ctrl, pmod, colr, srca, size, xy, gouraud, grda, depth))
        return;
    if (wp + 24 > list + LIST_WORDS)       /* a quad is at most 19 words */
        return;
    uint32_t g0 = 0x4210, g1 = 0x4210, g2 = 0x4210, g3 = 0x4210;
    if (pmod & 4) {                        /* Gouraud */
        if (gouraud) {
            g0 = gouraud[0]; g1 = gouraud[1]; g2 = gouraud[2]; g3 = gouraud[3];
        } else if ((uint32_t)grda * 8 + 8 <= VDP1_VRAM_SIZE) {
            const uint8_t *p = vram + grda * 8;
            g0 = be16(p); g1 = be16(p + 2); g2 = be16(p + 4); g3 = be16(p + 6);
        }
    }

    const struct tex_gains *light = NULL;
    uint32_t tparam = 0, pal = cur_pal, u0 = 0, v0 = 0;
    unsigned w = (size >> 8 & 0x3F) * 8, h = size & 0xFF;
    if (kind == 2) {
        const struct tex_slot *s = find((uint32_t)srca << 16 | size, false);
        int32_t off = lut_offset(colr);
        if (s && off >= 0) {
            tparam = s->param | (pmod & 0x40 ? 0 : 1u << 29);   /* SPD clear: 0 is clear */
            pal = (uint32_t)off >> 4;
            if (!gouraud && (pmod & 4) && grda >= 0x1A00 && off < LUT_CHIP_START &&
                (bright_corner(g0) | bright_corner(g1) | bright_corner(g2) | bright_corner(g3))) {
                unsigned slot = highlights[off/32];
                if (slot) {
                    light = &gains[slot-1];
                    pal = LUT_LIGHT_START/16 + 2*(slot-1);
                }
            }
            u0 = s->u;
            v0 = s->v;
        } else {
            missing++;
        }
    }
    if (tparam != cur_tex || (tparam && pal != cur_pal)) {
        *wp++ = PACK(FIFO_TEX_FORMAT, FIFO_PAL_FORMAT, 0, 0);
        *wp++ = cur_tex = tparam;
        *wp++ = cur_pal = pal;
    }

    uint32_t c0, c1, c2, c3;
    if (kind == 4 && (pmod & 4)) {
        c0 = gouraud_add(colr, g0); c1 = gouraud_add(colr, g1);
        c2 = gouraud_add(colr, g2); c3 = gouraud_add(colr, g3);
    } else if (kind == 4) {
        c0 = c1 = c2 = c3 = colr & 0x7FFFu;
    } else if (light) {
        c0 = lit_vertex(light, g0); c1 = lit_vertex(light, g1);
        c2 = lit_vertex(light, g2); c3 = lit_vertex(light, g3);
    } else {
        c0 = vertex_colour(g0); c1 = vertex_colour(g1);
        c2 = vertex_colour(g2); c3 = vertex_colour(g3);
    }
    /* All four corners at one depth: the first vertex sets it, the rest keep it. */
    uint32_t *o = wp;
    if (tparam) {
        /* Texture corners A-D, flipped by CMDCTRL bits 4 (H) and 5 (V). */
        uint32_t u1 = u0 + (w << 4), v1 = v0 + (h << 4);
        if (ctrl & 0x10) { uint32_t t = u0; u0 = u1; u1 = t; }
        if (ctrl & 0x20) { uint32_t t = v0; v0 = v1; v1 = t; }
        o[0] = PACK(FIFO_COLOR, FIFO_TEX_COORD, FIFO_VERTEX16, FIFO_COLOR);
        o[1] = c0; o[2] = v0 << 16 | u0; o[3] = xy_word(xy[0], xy[1]); o[4] = depth; o[5] = c1;
        o[6] = PACK(FIFO_TEX_COORD, FIFO_VERTEX_XY, FIFO_COLOR, FIFO_TEX_COORD);
        o[7] = v0 << 16 | u1; o[8] = xy_word(xy[2], xy[3]); o[9] = c2; o[10] = v1 << 16 | u1;
        o[11] = PACK(FIFO_VERTEX_XY, FIFO_COLOR, FIFO_TEX_COORD, FIFO_VERTEX_XY);
        o[12] = xy_word(xy[4], xy[5]); o[13] = c3; o[14] = v1 << 16 | u0; o[15] = xy_word(xy[6], xy[7]);
        wp = o + 16;
    } else {
        o[0] = PACK(FIFO_COLOR, FIFO_VERTEX16, FIFO_COLOR, FIFO_VERTEX_XY);
        o[1] = c0; o[2] = xy_word(xy[0], xy[1]); o[3] = depth; o[4] = c1; o[5] = xy_word(xy[2], xy[3]);
        o[6] = PACK(FIFO_COLOR, FIFO_VERTEX_XY, FIFO_COLOR, FIFO_VERTEX_XY);
        o[7] = c2; o[8] = xy_word(xy[4], xy[5]); o[9] = c3; o[10] = xy_word(xy[6], xy[7]);
        wp = o + 11;
    }
    drawn++;
}

PORT_HOT void vdp1_gx_draw(const struct vdp1_cmd *c, const uint16_t *gouraud)
{
    if ((c->ctrl & 15) == 1) {
        /* Two-corner scaled sprites. VDP1 includes the last pixel, GX
         * rasterizes up to the far edge. Keep the texture flip bits. */
        int x0 = c->xa, y0 = c->ya, x1 = c->xc + 1, y1 = c->yc + 1;
        if ((c->ctrl & 0xF00) == 0xA00) { /* centred model billboard */
            if (c->xb <= 0 || c->yb <= 0) return;
            x0 -= c->xb / 2;
            y0 -= c->yb / 2;
            x1 = x0 + c->xb;
            y1 = y0 + c->yb;
        }
        if (x1 <= 0 || x0 >= SAT_W || y1 <= 0 || y0 >= SAT_H)
            return;
        int16_t xy[8] = { x0, y0, x1, y0, x1, y1, x0, y1 };
        quad((c->ctrl & 0xFFF0u) | 2u, c->pmod, c->colr, c->srca, c->size, xy, gouraud, c->grda, c->z_bucket, 0);
        return;
    }
    quad(c->ctrl, c->pmod, c->colr, c->srca, c->size, &c->xa, gouraud, c->grda, c->z_bucket, 0);
}

PORT_HOT void vdp1_gx_draw_terrain(const struct terrain_cmd *c)
{
    quad(c->ctrl, c->pmod, c->colr, c->srca, c->size, &c->xa, c->gouraud, c->grda, c->z_bucket, 0);
}

static void release(const struct held_quad *q, unsigned id)
{
    if (wp + 32 > list + LIST_WORDS)
        return;
    *wp++ = PACK(FIFO_POLY_FORMAT, FIFO_BEGIN, 0, 0);
    *wp++ = POLY_ALPHA(HALF_ALPHA) | POLY_ID(id) | POLY_CULL_NONE | (fade ? POLY_FOG : 0);
    *wp++ = GL_QUADS;
    quad(q->ctrl, q->pmod, q->colr, q->srca, q->size, q->xy, q->gouraud, q->grda, 0, q->z);
}

/* The half-transparent quads blend with each other too, so they stay farthest first, each
 * with an ID unlike the last one's. One with mesh in front goes before all the mesh. */
static void release_held(void)
{
    releasing = true;
    unsigned k = 0;
    for (; k < n_glass && glass[k].meshes < n_mesh; k++)
        release(&glass[k], MESH_ID + 1 + k % 32);
    for (unsigned i = n_mesh; i-- > 0;)
        release(&mesh[i], MESH_ID);
    for (; k < n_glass; k++)
        release(&glass[k], MESH_ID + 1 + k % 32);
    releasing = false;
}

static unsigned list_words;

void vdp1_gx_vblank(void)
{
    if (!changed_pending)
        return;
    vramSetBankE(VRAM_E_LCD);
    for (unsigned k = 0; k < changed_pending; k++)
        for (unsigned i = 0; i < CHANGED_COLOURS; i++)
            VRAM_E[changed_at[k] + i] = changed[k][i];
    vramSetBankE(VRAM_E_TEX_PALETTE);
    changed_pending = 0;
}

static void take_palette_changes(void)
{
    if (!textures || changes_seen == textures->palette_changes)
        return;
    /* What the last picture changed may still be waiting; it has room of its own only
     * if this one leaves it, so the newest TEX_CHANGES are taken together. */
    uint32_t now = textures->palette_changes, first = now - changes_seen > TEX_CHANGES ? now - TEX_CHANGES : changes_seen;
    if (changed_pending)
        first = now > TEX_CHANGES ? now - TEX_CHANGES : 0;
    changed_pending = 0;                /* while they are filled in */
    unsigned n = 0;
    for (uint32_t c = first; c != now; c++) {
        uint32_t colr = textures->changed_palette[c % TEX_CHANGES];
        int32_t off = lut_offset(colr);
        if (off < 0 || off + CHANGED_COLOURS * 2 > LUT_CHIP_START)
            continue;
        for (unsigned i = 0; i < CHANGED_COLOURS; i++)
            changed[n][i] = be16(vram + 8u * colr + 2 * i) & 0x7FFF;
        changed_at[n++] = (uint32_t)off / 2;
        for (unsigned fog = 0; fog < 8; fog++)
            highlights[off / 32 + fog] = 0;     /* the brighter copy has the old colours */
    }
    changes_seen = now;
    changed_pending = n;
}

void vdp1_gx_finish(void)
{
    take_palette_changes();
    release_held();
    *wp++ = PACK(FIFO_END, FIFO_FLUSH, 0, 0);   /* the swap at the vblank after it */
    *wp++ = GL_TRANS_MANUALSORT;                /* see-through quads in the order sent */
    list_words = (unsigned)(wp - list);
    DC_FlushRange(list, list_words * 4);
}

void vdp1_gx_send(void)
{
    DMA_SRC(LIST_DMA) = (uint32_t)list;
    DMA_DEST(LIST_DMA) = (uint32_t)&GFX_FIFO;
    DMA_CR(LIST_DMA) = DMA_FIFO | list_words;
}

unsigned vdp1_gx_end(unsigned *polygons, unsigned *vertices)
{
    if (!polygons || !vertices) {
        vdp1_gx_finish();
        vdp1_gx_send();
        return drawn;
    }
    release_held();
    *wp++ = PACK(FIFO_END, 0, 0, 0);
    unsigned n = (unsigned)(wp - list);
    DC_FlushRange(list, n * 4);
    DMA_SRC(LIST_DMA) = (uint32_t)list;
    DMA_DEST(LIST_DMA) = (uint32_t)&GFX_FIFO;
    DMA_CR(LIST_DMA) = DMA_FIFO | n;
    vdp1_gx_wait();                          /* the counts reset at the swap */
    while (GFX_STATUS & BIT(27))
        ;
    *polygons = GFX_POLYGON_RAM_USAGE;
    *vertices = GFX_VERTEX_RAM_USAGE;
    glFlush(GL_TRANS_MANUALSORT);
    return drawn;
}

unsigned vdp1_gx_missing(void)
{
    return missing;
}

void vdp1_gx_tex_stats(unsigned *used, unsigned *dropped_out)
{
    *used = tex_used;
    *dropped_out = dropped;
}
