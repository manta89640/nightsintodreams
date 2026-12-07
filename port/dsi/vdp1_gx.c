#include <nds.h>
#include <string.h>

#include "common/be.h"
#include "common/hot.h"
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
static uint32_t tex_used;      /* bytes of bank A allocated */
static uint16_t depth;         /* commands drawn this frame: each one nearer */

/* A frame's geometry as a packed command list (GBATEK "DS 3D Geometry
 * Commands"): a word of up to four command ids, then their parameters.
 * vdp1_gx_end hands it to the geometry FIFO by DMA and returns at once; the
 * next frame waits for that DMA before it touches the 3D engine. */
#define LIST_WORDS (48 * 1024)
#define LIST_DMA   0                 /* DMA channel */
static uint32_t list[LIST_WORDS] __attribute__((aligned(32)));
static unsigned list_n, head, head_cmds;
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
    dropped = 0;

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

/* One command and its parameters, appended to the list. */
static inline void cmd(uint32_t id, unsigned n, uint32_t p0, uint32_t p1)
{
    if (head_cmds == 0 || head_cmds == 4) {
        head = list_n++;
        list[head] = 0;
        head_cmds = 0;
    }
    list[head] |= id << (8 * head_cmds++);
    if (n > 0)
        list[list_n++] = p0;
    if (n > 1)
        list[list_n++] = p1;
}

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
    list_n = 0;
    head_cmds = 0;                   /* no header open */
}

/* VDP1 Gouraud adds (colour - 16) to each channel; the DS multiplies, so 16 is full. */
static uint16_t vertex_colour(uint16_t g)
{
    unsigned r = g & 31, gr = g >> 5 & 31, b = g >> 10 & 31;
    return RGB15(r > 15 ? 31 : r * 2, gr > 15 ? 31 : gr * 2, b > 15 ? 31 : b * 2);
}

/* A Gouraud polygon's colour: each channel plus (gouraud - 16), saturated. */
static uint16_t gouraud_add(uint16_t colr, uint16_t g)
{
    uint16_t out = 0;
    for (int sh = 0; sh < 15; sh += 5) {
        int v = (colr >> sh & 31) + (g >> sh & 31) - 16;
        out |= (uint16_t)((v < 0 ? 0 : v > 31 ? 31 : v) << sh);
    }
    return out;
}

PORT_HOT void vdp1_gx_draw(const struct vdp1_cmd *c, const uint16_t *gouraud)
{
    unsigned kind = c->ctrl & 0xF;
    if (kind != 2 && kind != 4)            /* distorted sprites and polygons so far */
        return;
    if (list_n + 48 > LIST_WORDS)          /* a quad is at most 30 words */
        return;
    uint16_t g[4] = { 0x4210, 0x4210, 0x4210, 0x4210 };
    if (c->pmod & 4) {                     /* Gouraud */
        if (gouraud)
            memcpy(g, gouraud, sizeof g);
        else if ((uint32_t)c->grda * 8 + 8 <= VDP1_VRAM_SIZE)
            for (int i = 0; i < 4; i++)
                g[i] = be16(vram + c->grda * 8 + i * 2);
    }

    bool textured = false;
    unsigned w = (c->size >> 8 & 0x3F) * 8, h = c->size & 0xFF;
    if (kind == 2) {
        struct tex_slot *s = find((uint32_t)c->srca << 16 | c->size, false);
        int32_t pal = lut_offset(c->colr);
        if (s && pal >= 0) {
            cmd(FIFO_TEX_FORMAT, 1, s->param | (c->pmod & 0x40 ? 0 : 1u << 29), 0);   /* SPD clear: 0 is clear */
            cmd(FIFO_PAL_FORMAT, 1, (uint32_t)pal >> 4, 0);
            textured = true;
        } else {
            missing++;
        }
    }
    if (!textured)
        cmd(FIFO_TEX_FORMAT, 1, 0, 0);

    /* Texture corners A-D, flipped by CMDCTRL bits 4 (H) and 5 (V). */
    int16_t u0 = 0, u1 = (int16_t)(w << 4), v0 = 0, v1 = (int16_t)(h << 4);
    if (c->ctrl & 0x10) { int16_t t = u0; u0 = u1; u1 = t; }
    if (c->ctrl & 0x20) { int16_t t = v0; v0 = v1; v1 = t; }
    const int16_t uv[4][2] = { { u0, v0 }, { u1, v0 }, { u1, v1 }, { u0, v1 } };
    const int16_t xy[4][2] = { { c->xa, c->ya }, { c->xb, c->yb }, { c->xc, c->yc }, { c->xd, c->yd } };

    cmd(FIFO_BEGIN, 1, GL_QUADS, 0);
    for (int i = 0; i < 4; i++) {
        uint16_t colour;
        if (kind == 4 && (c->pmod & 4))
            colour = gouraud_add(c->colr, g[i]);
        else if (kind == 4)
            colour = c->colr & 0x7FFF;
        else
            colour = vertex_colour(g[i]);
        cmd(FIFO_COLOR, 1, colour, 0);
        if (textured)
            cmd(FIFO_TEX_COORD, 1, (uint32_t)(uint16_t)uv[i][1] << 16 | (uint16_t)uv[i][0], 0);
        cmd(FIFO_VERTEX16, 2, (uint32_t)(uint16_t)xy[i][1] << 16 | (uint16_t)xy[i][0], (uint16_t)depth);
    }
    cmd(FIFO_END, 0, 0, 0);
    depth++;
}

unsigned vdp1_gx_end(unsigned *polygons, unsigned *vertices)
{
    bool count = polygons && vertices;
    if (!count)
        cmd(FIFO_FLUSH, 1, 0, 0);            /* swap buffers at the next vblank */
    DC_FlushRange(list, list_n * 4);
    DMA_SRC(LIST_DMA) = (uint32_t)list;
    DMA_DEST(LIST_DMA) = (uint32_t)&GFX_FIFO;
    DMA_CR(LIST_DMA) = DMA_FIFO | list_n;
    if (count) {                             /* the counts reset at the swap */
        vdp1_gx_wait();
        while (GFX_STATUS & BIT(27))
            ;
        *polygons = GFX_POLYGON_RAM_USAGE;
        *vertices = GFX_VERTEX_RAM_USAGE;
        glFlush(0);
    }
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
