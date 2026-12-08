#include <nds.h>
#include <string.h>

#include "common/be.h"
#include "common/hot.h"
#include "common/terrain.h"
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

#define TEX_SLOTS 1024
#define BANK      (128 * 1024)
#define TEX_VRAM  (2 * BANK)    /* banks A and C, texture slots 0 and 1 */

struct tex_slot {
    uint32_t key;      /* srca << 16 | size; 0 = empty */
    uint32_t param;    /* TEXIMAGE_PARAM without the transparency bit */
};

static const uint8_t *vram;
static struct tex_slot tex[TEX_SLOTS];
static uint32_t tex_used;      /* bytes of texture VRAM allocated */
static uint32_t pal_extra;     /* bytes of Bank E allocated past LUT_LAND */
static uint16_t depth;         /* commands drawn this frame: each one nearer */
static bool in_quads;          /* whether FIFO_BEGIN(GL_QUADS) is open */
static int16_t bucket_z[512];  /* Z-buffer-matched ortho Z per Saturn Z-bucket */
static bool bucket_z_ready;

#define PAL_EXTRA_START ((LUT_DYN_END - LUT_DYN_START) + (LUT_LAND_END - LUT_LAND_START))
#define PAL_BANK_SIZE   (64 * 1024)

static void init_bucket_z(void)
{
    if (bucket_z_ready)
        return;
    /* Matches terrain_gx perspective: n = 0.5, f = 512.0 GX units (1 GX = 32 world).
     * Bucket b is ~b * 8 world units = b * 0.25 GX units.
     * Z_ndc = (f+n)/(f-n) - (2*f*n)/(f-n) / z_gx; ortho z_vtx = -Z_ndc * 16384. */
    const double n = 0.5, f = 512.0;
    const double A = (f + n) / (f - n);
    const double B = (2.0 * f * n) / (f - n);
    for (int b = 0; b < 512; b++) {
        double z_gx = (double)b * 0.25;
        if (z_gx < n)
            z_gx = n;
        double z_ndc = A - B / z_gx;
        int v = (int)(-z_ndc * 16384.0);
        if (v > 16380) v = 16380;
        if (v < -16380) v = -16380;
        bucket_z[b] = (int16_t)v;
    }
    bucket_z_ready = true;
}

/* A frame's geometry as a packed command list (GBATEK "DS 3D Geometry
 * Commands"): a word of up to four command ids, then their parameters.
 * vdp1_gx_end hands it to the geometry FIFO by DMA and returns at once; the
 * next frame waits for that DMA before it touches the 3D engine. */
#define LIST_WORDS (48 * 1024)
#define LIST_DMA   0                 /* DMA channel */
static uint32_t list[LIST_WORDS] __attribute__((aligned(32)));
static unsigned missing;
static unsigned dropped;       /* textures that didn't fit */

static int32_t lut_offset(uint16_t colr)
{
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

void vdp1_gx_upload_begin(const uint8_t *image)
{
    vram = image;
    memset(tex, 0, sizeof tex);
    tex_used = 0;
    pal_extra = PAL_EXTRA_START;
    dropped = 0;
    init_bucket_z();

    vramSetBankE(VRAM_E_LCD);
    unsigned n = 0;
    for (uint32_t a = LUT_DYN_START; a < LUT_DYN_END; a += 2)
        VRAM_E[n++] = be16(vram + a) & 0x7FFF;
    for (uint32_t a = LUT_LAND_START; a < LUT_LAND_END; a += 2)
        VRAM_E[n++] = be16(vram + a) & 0x7FFF;
    vramSetBankE(VRAM_E_TEX_PALETTE);
    vramSetBankA(VRAM_A_LCD);
    vramSetBankC(VRAM_C_LCD);
}

/* Only 4-bpp colour-table textures so far (the terrain's mode). Rows are
 * padded to a power of two with the last texel repeated, so edges sampled
 * in perspective don't show the padding. */
void vdp1_gx_upload_texture(uint16_t srca, uint16_t size, uint16_t pmod)
{
    unsigned w = (size >> 8 & 0x3F) * 8, h = size & 0xFF;
    unsigned mode = pmod >> 3 & 7;
    uint32_t key = (uint32_t)srca << 16 | size;
    if (mode != 1 || !w || !h || find(key, false))
        return;
    unsigned cw = size_code(w), ch = size_code(h);
    unsigned tw = 8u << cw, th = 8u << ch;
    uint32_t bytes = tw * th / 2;
    if (tex_used < BANK && tex_used + bytes > BANK)
        tex_used = BANK;                      /* a texture stays in one bank */
    if (tex_used + bytes > TEX_VRAM) {
        dropped++;
        return;
    }
    struct tex_slot *s = find(key, true);
    if (!s)
        return;

    static uint8_t row[512];
    const uint8_t *src = vram + (uint32_t)srca * 8;
    uint16_t *dst = tex_used < BANK ? (uint16_t *)((uint8_t *)VRAM_A + tex_used)
                                    : (uint16_t *)((uint8_t *)VRAM_C + tex_used - BANK);
    for (unsigned y = 0; y < th; y++) {
        const uint8_t *in = src + (y < h ? y : h - 1) * (w / 2);
        for (unsigned x = 0; x < tw / 2; x++) {
            uint8_t b = in[x < w / 2 ? x : w / 2 - 1];
            if (x >= w / 2)
                b = (uint8_t)((b & 15) << 4 | (b & 15));       /* repeat the last texel */
            row[x] = (uint8_t)(b >> 4 | b << 4);           /* VDP1: left texel high */
        }
        for (unsigned x = 0; x < tw / 2; x += 2)              /* VRAM: no byte writes */
            dst[(y * tw / 2 + x) / 2] = (uint16_t)(row[x] | row[x + 1] << 8);
    }
    s->key = key;
    s->param = tex_used >> 3 | cw << 20 | ch << 23 | 3u << 26;   /* 16 colours */
    tex_used += bytes;
}

bool vdp1_gx_alloc_atlas(unsigned w, unsigned h, const uint8_t *pix4bpp,
                         const uint16_t *pal16, uint32_t *out_tex_param,
                         uint32_t *out_pal_base)
{
    unsigned cw = size_code(w), ch = size_code(h);
    uint32_t bytes = (8u << cw) * (8u << ch) / 2;
    if (tex_used < BANK && tex_used + bytes > BANK)
        tex_used = BANK;
    if (tex_used + bytes > TEX_VRAM || pal_extra + 32 > PAL_BANK_SIZE)
        return false;

    uint16_t *dst = tex_used < BANK ? (uint16_t *)((uint8_t *)VRAM_A + tex_used)
                                    : (uint16_t *)((uint8_t *)VRAM_C + tex_used - BANK);
    for (uint32_t i = 0; i < bytes; i += 2)
        dst[i / 2] = (uint16_t)(pix4bpp[i] | (uint16_t)pix4bpp[i + 1] << 8);

    vramSetBankE(VRAM_E_LCD);
    uint16_t *pdst = (uint16_t *)((uint8_t *)VRAM_E + pal_extra);
    for (unsigned i = 0; i < 16; i++)
        pdst[i] = pal16[i] & 0x7FFF;
    vramSetBankE(VRAM_E_TEX_PALETTE);

    *out_tex_param = (tex_used >> 3) | (cw << 20) | (ch << 23) | (3u << 26);
    *out_pal_base = pal_extra >> 4;
    tex_used += bytes;
    pal_extra += 32;
    return true;
}

uint32_t vdp1_gx_tex_param(uint16_t srca, uint16_t size, uint16_t pmod)
{
    const struct tex_slot *s = find((uint32_t)srca << 16 | size, false);
    if (!s)
        return 0;
    return s->param | (pmod & 0x40 ? 0 : 1u << 29);
}

int32_t vdp1_gx_lut_offset(uint16_t colr)
{
    return lut_offset(colr);
}

void vdp1_gx_upload_end(void)
{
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
#define FIFO_MTX_MODE     REG2ID(MATRIX_CONTROL)
#define FIFO_MTX_IDENTITY REG2ID(MATRIX_IDENTITY)
#define FIFO_MTX_LOAD_4x4 REG2ID(MATRIX_LOAD4x4)

void vdp1_gx_begin(void)
{
    vdp1_gx_wait();
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrthof32(0, SAT_W, SAT_H, 0, -4096, 4096);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE);
    depth = 0;
    missing = 0;
    wp = list;
    /* Every command is a quad: one vertex list holds the frame. The texture
     * in force is latched by each polygon as its last vertex arrives, so it
     * may change between quads. */
    *wp++ = PACK(FIFO_BEGIN, FIFO_TEX_FORMAT, 0, 0);
    *wp++ = GL_QUADS;
    *wp++ = cur_tex = 0;
    cur_pal = ~0u;
    in_quads = true;
}

void vdp1_gx_begin_3d(void)
{
    vdp1_gx_wait();
    depth = 0;
    missing = 0;
    wp = list;
    cur_tex = ~0u;
    cur_pal = ~0u;
    in_quads = false;
}

uint32_t *vdp1_gx_reserve(unsigned words)
{
    if (wp + words + 8 > list + LIST_WORDS)
        return NULL;
    return wp;
}

void vdp1_gx_commit(uint32_t *new_wp)
{
    wp = new_wp;
}

PORT_HOT void vdp1_gx_append(const uint32_t *words, unsigned count)
{
    if (!count || wp + count + 8 > list + LIST_WORDS)
        return;
    memcpy(wp, words, count * 4);
    wp += count;
}

void vdp1_gx_begin_models(void)
{
    if (wp + 32 > list + LIST_WORDS)
        return;
    /* Switch projection to ortho (0..352, 224..0, -16384..16384) inside the
     * FIFO stream so it runs strictly after 3D terrain commands. */
    *wp++ = PACK(FIFO_MTX_MODE, FIFO_MTX_LOAD_4x4, FIFO_MTX_MODE, FIFO_MTX_IDENTITY);
    *wp++ = GL_PROJECTION;
    *wp++ = (uint32_t)((2 << 24) / SAT_W); *wp++ = 0; *wp++ = 0; *wp++ = 0;
    *wp++ = 0; *wp++ = (uint32_t)(-((2 << 24) / SAT_H)); *wp++ = 0; *wp++ = 0;
    *wp++ = 0; *wp++ = 0; *wp++ = (uint32_t)(-1024); *wp++ = 0;
    *wp++ = (uint32_t)(-4096); *wp++ = 4096; *wp++ = 0; *wp++ = 4096;
    *wp++ = GL_MODELVIEW;
    *wp++ = PACK(FIFO_POLY_FORMAT, FIFO_BEGIN, FIFO_TEX_FORMAT, 0);
    *wp++ = POLY_ALPHA(31) | POLY_CULL_NONE;
    *wp++ = GL_QUADS;
    *wp++ = cur_tex = 0;
    cur_pal = ~0u;
    in_quads = true;
}

/* VDP1 Gouraud adds (colour - 16) to each channel, saturated: add_sat[c + g]. */
static const uint8_t add_sat[64] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
    16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
    31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31,
};
/* The DS multiplies a texel by the vertex colour, so 16, the VDP1's neutral
 * Gouraud value, is doubled to full: twice[g], saturated. */
static const uint8_t twice[32] = {
    0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30,
    31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31,
};

static inline uint32_t vertex_colour(uint32_t g)
{
    return twice[g & 31] | (uint32_t)twice[g >> 5 & 31] << 5 | (uint32_t)twice[g >> 10 & 31] << 10;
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

/* One VDP1 quad: ctrl, pmod, colr, srca, size and the corners A-D (xy[8]),
 * its Gouraud colours g (or NULL to read CMDGRDA, at grda). */
static PORT_HOT void quad_z(uint16_t ctrl, uint16_t pmod, uint16_t colr, uint16_t srca, uint16_t size,
                            const int16_t *xy, const uint16_t *gouraud, uint16_t grda, int16_t z_val)
{
    unsigned kind = ctrl & 0xF;
    int16_t box[8];
    if (kind == 0 || kind == 1) {          /* normal and scaled sprites: their box */
        int16_t x1 = kind ? xy[4] : (int16_t)(xy[0] + (size >> 8 & 0x3F) * 8 - 1);
        int16_t y1 = kind ? xy[5] : (int16_t)(xy[1] + (size & 0xFF) - 1);
        box[0] = xy[0]; box[1] = xy[1]; box[2] = x1; box[3] = xy[1];
        box[4] = x1; box[5] = y1; box[6] = xy[0]; box[7] = y1;
        xy = box;
        kind = 2;
    }
    if (kind != 2 && kind != 4)            /* sprites and polygons so far */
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

    uint32_t tparam = 0, pal = cur_pal;
    unsigned w = (size >> 8 & 0x3F) * 8, h = size & 0xFF;
    if (kind == 2) {
        const struct tex_slot *s = find((uint32_t)srca << 16 | size, false);
        int32_t off = lut_offset(colr);
        if (s && off >= 0) {
            tparam = s->param | (pmod & 0x40 ? 0 : 1u << 29);   /* SPD clear: 0 is clear */
            pal = (uint32_t)off >> 4;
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
    } else {
        c0 = vertex_colour(g0); c1 = vertex_colour(g1);
        c2 = vertex_colour(g2); c3 = vertex_colour(g3);
    }
    /* All four corners at one depth: the first vertex sets it, the rest keep it. */
    uint32_t *o = wp;
    uint32_t zv = (uint32_t)(uint16_t)z_val;
    if (tparam) {
        /* Texture corners A-D, flipped by CMDCTRL bits 4 (H) and 5 (V). */
        uint32_t u0 = 0, u1 = w << 4, v0 = 0, v1 = h << 4;
        if (ctrl & 0x10) { uint32_t t = u0; u0 = u1; u1 = t; }
        if (ctrl & 0x20) { uint32_t t = v0; v0 = v1; v1 = t; }
        o[0] = PACK(FIFO_COLOR, FIFO_TEX_COORD, FIFO_VERTEX16, FIFO_COLOR);
        o[1] = c0; o[2] = v0 << 16 | u0; o[3] = xy_word(xy[0], xy[1]); o[4] = zv; o[5] = c1;
        o[6] = PACK(FIFO_TEX_COORD, FIFO_VERTEX_XY, FIFO_COLOR, FIFO_TEX_COORD);
        o[7] = v0 << 16 | u1; o[8] = xy_word(xy[2], xy[3]); o[9] = c2; o[10] = v1 << 16 | u1;
        o[11] = PACK(FIFO_VERTEX_XY, FIFO_COLOR, FIFO_TEX_COORD, FIFO_VERTEX_XY);
        o[12] = xy_word(xy[4], xy[5]); o[13] = c3; o[14] = v1 << 16 | u0; o[15] = xy_word(xy[6], xy[7]);
        wp = o + 16;
    } else {
        o[0] = PACK(FIFO_COLOR, FIFO_VERTEX16, FIFO_COLOR, FIFO_VERTEX_XY);
        o[1] = c0; o[2] = xy_word(xy[0], xy[1]); o[3] = zv; o[4] = c1; o[5] = xy_word(xy[2], xy[3]);
        o[6] = PACK(FIFO_COLOR, FIFO_VERTEX_XY, FIFO_COLOR, FIFO_VERTEX_XY);
        o[7] = c2; o[8] = xy_word(xy[4], xy[5]); o[9] = c3; o[10] = xy_word(xy[6], xy[7]);
        wp = o + 11;
    }
    depth++;
}

PORT_HOT void vdp1_gx_draw(const struct vdp1_cmd *c, const uint16_t *gouraud)
{
    quad_z(c->ctrl, c->pmod, c->colr, c->srca, c->size, &c->xa, gouraud, c->grda, (int16_t)depth);
}

PORT_HOT void vdp1_gx_draw_bucket(const struct vdp1_cmd *c, const uint16_t *gouraud,
                                  int z_bucket, uint16_t sub_order)
{
    if (z_bucket < 0) z_bucket = 0;
    if (z_bucket > 511) z_bucket = 511;
    int32_t z = (int32_t)bucket_z[z_bucket] + (int32_t)(sub_order > 16 ? 16 : sub_order);
    if (z > 16382) z = 16382;
    quad_z(c->ctrl, c->pmod, c->colr, c->srca, c->size, &c->xa, gouraud, c->grda, (int16_t)z);
}

PORT_HOT void vdp1_gx_draw_terrain(const struct terrain_cmd *c)
{
    quad_z(c->ctrl, c->pmod, c->colr, c->srca, c->size, &c->xa, c->gouraud, c->grda, (int16_t)depth);
}

static unsigned list_words;

void vdp1_gx_finish(void)
{
    if (in_quads) {
        *wp++ = PACK(FIFO_END, FIFO_FLUSH, 0, 0);   /* the swap at the vblank after it */
        *wp++ = 0;
        in_quads = false;
    } else {
        *wp++ = PACK(FIFO_FLUSH, 0, 0, 0);
        *wp++ = 0;
    }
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
        return depth;
    }
    if (in_quads) {
        *wp++ = PACK(FIFO_END, 0, 0, 0);
        in_quads = false;
    }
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
    glFlush(0);
    return depth;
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
