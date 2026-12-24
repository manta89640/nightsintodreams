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

/* Textures: VDP1's 4-bpp pixels as they are, packed into three atlases, one a
 * texture bank (A, C, D: texture slots 0-2), each a 1024x256 DS texture of 16
 * colours. A VDP1 texture is a rectangle in one of them, reached by its place
 * added to the texture coordinates, so nothing is padded: a stage's 300 KB
 * (docs/textures.md) need 300 KB here. */
#define TEX_SLOTS 4096
#define BANK      (128 * 1024)
#define BANKS     3
#define ATLAS_W   1024
#define ATLAS_H   256

struct tex_slot {
    uint32_t key;      /* srca << 16 | size; 0 = empty */
    uint16_t x, y;     /* its place in the atlas */
    uint8_t bank;      /* which atlas; 0xFF: didn't fit */
};

static const uint8_t *vram;
static struct tex_slot tex[TEX_SLOTS];
static uint16_t tex_order[TEX_SLOTS];   /* the slots in use, as they were asked for */
static unsigned tex_count;
static uint32_t tex_used;      /* bytes of pixels placed */
static uint16_t depth;         /* commands drawn this frame: each one nearer */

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
    unsigned h = (key * 2654435761u) >> 20;   /* 12 bits */
    for (unsigned i = 0; i < TEX_SLOTS; i++) {
        struct tex_slot *s = &tex[(h + i) & (TEX_SLOTS - 1)];
        if (s->key == key || (insert && !s->key))
            return s;
        if (!s->key)
            return NULL;
    }
    return NULL;
}

void vdp1_gx_upload_begin(const uint8_t *image)
{
    vram = image;
    memset(tex, 0, sizeof tex);
    tex_count = 0;
    tex_used = 0;
    dropped = 0;

    vramSetBankE(VRAM_E_LCD);
    unsigned n = 0;
    for (uint32_t a = LUT_DYN_START; a < LUT_DYN_END; a += 2)
        VRAM_E[n++] = be16(vram + a) & 0x7FFF;
    for (uint32_t a = LUT_LAND_START; a < LUT_LAND_END; a += 2)
        VRAM_E[n++] = be16(vram + a) & 0x7FFF;
    vramSetBankE(VRAM_E_TEX_PALETTE);
}

/* Notes a texture for vdp1_gx_upload_end to place. Only 4-bpp textures (a
 * colour table's, mode 1, or a colour bank's, mode 0). */
void vdp1_gx_upload_texture(uint16_t srca, uint16_t size, uint16_t pmod)
{
    unsigned w = (size >> 8 & 0x3F) * 8, h = size & 0xFF;
    unsigned mode = pmod >> 3 & 7;
    uint32_t key = (uint32_t)srca << 16 | size;
    if (mode > 1 || !w || !h || (uint32_t)srca * 8 + w * h / 2 > VDP1_VRAM_SIZE || find(key, false))
        return;
    struct tex_slot *s = tex_count < TEX_SLOTS / 2 ? find(key, true) : NULL;
    if (!s) {
        dropped++;
        return;
    }
    s->key = key;
    s->bank = 0xFF;
    tex_order[tex_count++] = (uint16_t)(s - tex);
}

/* Shelves: a row of textures of about one height, across an atlas. */
struct shelf {
    uint16_t y, h, x;
    uint8_t bank;
};

void vdp1_gx_upload_end(void)
{
    /* The tallest first, so a shelf's textures are close in height. */
    static uint16_t order[TEX_SLOTS / 2];
    static uint16_t first[257];
    memset(first, 0, sizeof first);
    for (unsigned i = 0; i < tex_count; i++)
        first[256 - (tex[tex_order[i]].key & 0xFF)]++;
    for (unsigned i = 0, at = 0; i <= 256; i++) {
        unsigned n = first[i];
        first[i] = (uint16_t)at;
        at += n;
    }
    for (unsigned i = 0; i < tex_count; i++)
        order[first[256 - (tex[tex_order[i]].key & 0xFF)]++] = tex_order[i];

    static struct shelf shelves[512];
    unsigned n_shelves = 0;
    unsigned next_y[BANKS] = { 0 };
    vramSetBankA(VRAM_A_LCD);
    vramSetBankC(VRAM_C_LCD);
    vramSetBankD(VRAM_D_LCD);
    uint16_t *const banks[BANKS] = { VRAM_A, VRAM_C, VRAM_D };
    for (unsigned i = 0; i < tex_count; i++) {
        struct tex_slot *s = &tex[order[i]];
        unsigned w = (s->key >> 8 & 0x3F) * 8, h = s->key & 0xFF;
        struct shelf *sh = NULL;
        for (unsigned k = 0; k < n_shelves && !sh; k++)
            if (shelves[k].h >= h && shelves[k].x + w <= ATLAS_W)
                sh = &shelves[k];
        for (unsigned b = 0; b < BANKS && !sh && n_shelves < 512; b++)
            if (next_y[b] + h <= ATLAS_H) {
                sh = &shelves[n_shelves++];
                *sh = (struct shelf){ .y = (uint16_t)next_y[b], .h = (uint16_t)h, .x = 0, .bank = (uint8_t)b };
                next_y[b] += h;
            }
        if (!sh) {
            dropped++;
            continue;
        }
        s->bank = sh->bank;
        s->x = sh->x;
        s->y = sh->y;
        sh->x = (uint16_t)(sh->x + w);
        tex_used += w * h / 2;

        /* VDP1 has the left texel in a byte's high half, the DS in its low
         * half; VRAM takes no byte writes. w is a multiple of 8. */
        const uint8_t *src = vram + (s->key >> 16) * 8;
        for (unsigned y = 0; y < h; y++) {
            uint16_t *dst = banks[s->bank] + ((s->y + y) * ATLAS_W + s->x) / 4;
            for (unsigned x = 0; x < w / 2; x += 2) {
                uint8_t a = src[x], b = src[x + 1];
                *dst++ = (uint16_t)((uint8_t)(a >> 4 | a << 4) | (uint8_t)(b >> 4 | b << 4) << 8);
            }
            src += w / 2;
        }
    }
    vramSetBankA(VRAM_A_TEXTURE_SLOT0);
    vramSetBankC(VRAM_C_TEXTURE_SLOT1);
    vramSetBankD(VRAM_D_TEXTURE_SLOT2);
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
static PORT_HOT void quad(uint16_t ctrl, uint16_t pmod, uint16_t colr, uint16_t srca, uint16_t size,
                          const int16_t *xy, const uint16_t *gouraud, uint16_t grda)
{
    unsigned kind = ctrl & 0xF;
    int16_t box[8];
    if (kind == 0 || kind == 1) {
        /* Normal and scaled sprites: their box. VDP1 draws its far edges;
         * the DS stops short of a polygon's, so they go one further. */
        int x0 = xy[0], y0 = xy[1], x1, y1;
        unsigned zoom = ctrl >> 8 & 15;
        if (kind == 0) {
            x1 = x0 + (int)(size >> 8 & 0x3F) * 8;
            y1 = y0 + (int)(size & 0xFF);
        } else if (zoom) {
            /* A is the zoom point: left, centre or right of the box, and its
             * top, middle or bottom; B is the box's size. */
            int sw = xy[2], sh = xy[3];
            if ((zoom & 3) == 2)
                x0 -= sw / 2;
            else if ((zoom & 3) == 3)
                x0 -= sw;
            if (zoom >> 2 == 2)
                y0 -= sh / 2;
            else if (zoom >> 2 == 3)
                y0 -= sh;
            x1 = x0 + sw + 1;
            y1 = y0 + sh + 1;
        } else {
            x1 = xy[4] + 1;
            y1 = xy[5] + 1;
        }
        box[0] = (int16_t)x0; box[1] = (int16_t)y0; box[2] = (int16_t)x1; box[3] = (int16_t)y0;
        box[4] = (int16_t)x1; box[5] = (int16_t)y1; box[6] = (int16_t)x0; box[7] = (int16_t)y1;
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
    unsigned tx = 0, ty = 0;
    if (kind == 2) {
        const struct tex_slot *s = find((uint32_t)srca << 16 | size, false);
        int32_t off = lut_offset(colr);
        if (s && s->bank != 0xFF && off >= 0) {
            /* the atlas: 16 colours, 1024 by 256; SPD clear: colour 0 is clear */
            tparam = (uint32_t)s->bank * (BANK >> 3) | 7u << 20 | 5u << 23 | 3u << 26 | (pmod & 0x40 ? 0 : 1u << 29);
            pal = (uint32_t)off >> 4;
            tx = s->x;
            ty = s->y;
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
    if (tparam) {
        /* Texture corners A-D, flipped by CMDCTRL bits 4 (H) and 5 (V). The
         * far corners stop a sixteenth short of the next texel: coordinates
         * are interpolated between the corners', never past them, so no dot
         * takes a texel of the texture's neighbour in the atlas. */
        uint32_t u0 = tx << 4, u1 = ((tx + w) << 4) - 1, v0 = ty << 4, v1 = ((ty + h) << 4) - 1;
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
    depth++;
}

PORT_HOT void vdp1_gx_draw(const struct vdp1_cmd *c, const uint16_t *gouraud)
{
    quad(c->ctrl, c->pmod, c->colr, c->srca, c->size, &c->xa, gouraud, c->grda);
}

PORT_HOT void vdp1_gx_draw_terrain(const struct terrain_cmd *c)
{
    quad(c->ctrl, c->pmod, c->colr, c->srca, c->size, &c->xa, c->gouraud, c->grda);
}

static unsigned list_words;

void vdp1_gx_finish(void)
{
    *wp++ = PACK(FIFO_END, FIFO_FLUSH, 0, 0);   /* the swap at the vblank after it */
    *wp++ = 0;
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
