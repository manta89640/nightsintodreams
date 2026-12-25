#include <nds.h>
#include <string.h>

#include "common/be.h"
#include "front_gx.h"

#define SAT_W 352
#define SAT_H 224
#define VDP1_BYTES 0x80000u

/* Texture palettes, 64 KB in bank E: the colour RAM, then the part of VDP1's
 * memory where the game keeps its colour tables. */
#define CRAM_BYTES 0x1000u
#define LUT_START  0x10000u
#define LUT_BYTES  0x9800u

#define TEX_BYTES  (256u * 1024)         /* banks A and C, texture slots 0 and 1 */
#define TEX_MAX    256

/* CMDPMOD */
enum { MODE_BANK16 = 0, MODE_LUT16 = 1, MODE_BANK256 = 4 };
enum { PMOD_GOURAUD = 4, PMOD_SOLID = 0x40, PMOD_MESH = 0x100, HALF_CLEAR = 3 };
enum { CMD_SCALED = 1, CMD_POLYGON = 4 };

struct texture {
    uint16_t srca, size;
    uint32_t param;                      /* TEXIMAGE_PARAM without flips */
};

static struct texture textures[TEX_MAX];
static unsigned n_textures;
static uint32_t used;
static const uint8_t *vram;

static unsigned colour_mode(uint16_t pmod)
{
    return pmod >> 3 & 7;
}

static bool has_256(uint16_t pmod)
{
    return colour_mode(pmod) >= 2;
}

void front_gx_open(const uint8_t *vdp1_vram, const uint8_t *cram)
{
    vram = vdp1_vram;
    n_textures = 0;
    used = 0;
    vramSetBankA(VRAM_A_LCD);
    vramSetBankC(VRAM_C_LCD);
    vramSetBankE(VRAM_E_LCD);
    uint16_t *to = VRAM_E;
    for (unsigned i = 0; i < CRAM_BYTES; i += 2)
        *to++ = be16(cram + i) & 0x7FFF;
    for (unsigned i = 0; i < LUT_BYTES; i += 2)
        *to++ = be16(vram + LUT_START + i) & 0x7FFF;
    vramSetBankE(VRAM_E_TEX_PALETTE);
}

void front_gx_colours(const uint8_t *cram, unsigned first, unsigned n)
{
    vramSetBankE(VRAM_E_LCD);
    for (unsigned i = first; i < first + n; i++)
        VRAM_E[i] = be16(cram + 2 * i) & 0x7FFF;
    vramSetBankE(VRAM_E_TEX_PALETTE);
}

static const struct texture *find(uint16_t srca, uint16_t size)
{
    for (unsigned i = 0; i < n_textures; i++)
        if (textures[i].srca == srca && textures[i].size == size)
            return &textures[i];
    return NULL;
}

/* The smallest DS texture size that holds n: 8 << code. */
static unsigned size_code(unsigned n)
{
    unsigned code = 0;
    while (8u << code < n)
        code++;
    return code;
}

bool front_gx_texture(uint16_t srca, uint16_t size, uint16_t pmod)
{
    unsigned w = (size >> 8 & 0x3F) * 8, h = size & 0xFF;
    bool full = has_256(pmod);
    if (!w || !h || find(srca, size))
        return true;
    unsigned cw = size_code(w), ch = size_code(h);
    unsigned row = (full ? 8u : 4u) << cw, from_row = full ? w : w / 2;
    uint32_t bytes = (row * h + 7) & ~7u;  /* the rows below, which nothing draws, are the next one's */
    /* A texture can't lie across the two banks' ends as they are written here. */
    if (used < TEX_BYTES / 2 && used + bytes > TEX_BYTES / 2)
        used = TEX_BYTES / 2;
    if (n_textures == TEX_MAX || used + bytes > TEX_BYTES || srca * 8u + from_row * h > VDP1_BYTES)
        return false;
    uint16_t *to = used < TEX_BYTES / 2 ? VRAM_A + used / 2 : VRAM_C + (used - TEX_BYTES / 2) / 2;
    const uint8_t *from = vram + srca * 8u;
    for (unsigned y = 0; y < h; y++, from += from_row)
        for (unsigned x = 0; x < row; x += 2) {
            unsigned v = 0;
            if (x < from_row) {
                v = from[x] | from[x + 1] << 8;
                if (!full)               /* the left dot is in a byte's high half there, in its low half here */
                    v = (v & 0x0F0F) << 4 | (v >> 4 & 0x0F0F);
            }
            *to++ = (uint16_t)v;
        }
    textures[n_textures++] = (struct texture){
        srca, size, used >> 3 | cw << 20 | ch << 23 | (uint32_t)(full ? GL_RGB256 : GL_RGB16) << 26 };
    used += bytes;
    return true;
}

void front_gx_close(void)
{
    vramSetBankA(VRAM_A_TEXTURE_SLOT0);
    vramSetBankC(VRAM_C_TEXTURE_SLOT1);
}

/* The byte in bank E where the command's colours start, or -1. */
static int32_t palette_at(uint16_t pmod, uint16_t colr)
{
    switch (colour_mode(pmod)) {
    case MODE_BANK16:
        return (colr & 0x7F0) * 2;
    case MODE_BANK256:
        return (colr & 0x700) * 2;
    case MODE_LUT16: {
        uint32_t at = colr * 8u - LUT_START;
        return at < LUT_BYTES ? (int32_t)(CRAM_BYTES + at) : -1;
    }
    default:
        return -1;
    }
}

/* VDP1 adds a Gouraud colour less 16 to each channel; the DS multiplies. Twice
 * the colour, saturated, is the nearest: 16 changes nothing in both. */
static uint32_t twice(uint32_t g)
{
    return ((g & 0x3DEFu) << 1) | ((g & 0x4210u) >> 4) * 31u;
}

/* The same for a plain polygon, which can have the sum itself. */
static uint32_t shaded(uint32_t colour, uint32_t g)
{
    uint32_t out = 0;
    for (unsigned shift = 0; shift < 15; shift += 5) {
        int c = (int)(colour >> shift & 31) + (int)(g >> shift & 31) - 16;
        out |= (uint32_t)(c < 0 ? 0 : c > 31 ? 31 : c) << shift;
    }
    return out;
}

static bool draw_one(const struct vdp1_cmd *c, int z)
{
    unsigned type = c->ctrl & 15;
    unsigned w = (c->size >> 8 & 0x3F) * 8, h = c->size & 0xFF;
    int16_t xy[8] = { c->xa, c->ya, c->xb, c->yb, c->xc, c->yc, c->xd, c->yd };
    if (type > CMD_POLYGON)
        return true;                     /* lines: these screens have none */
    if (type <= CMD_SCALED) {
        int x1 = type ? c->xc + 1 : c->xa + (int)w, y1 = type ? c->yc + 1 : c->ya + (int)h;
        const int16_t box[8] = { c->xa, c->ya, (int16_t)x1, c->ya, (int16_t)x1, (int16_t)y1, c->xa, (int16_t)y1 };
        memcpy(xy, box, sizeof xy);
    }
    const uint8_t *g = c->pmod & PMOD_GOURAUD && c->grda ? vram + c->grda * 8u : NULL;
    const struct texture *t = NULL;
    int32_t palette = 0;
    if (type < CMD_POLYGON) {
        t = find(c->srca, c->size);
        palette = palette_at(c->pmod, c->colr);
        if (!t || palette < 0)
            return false;
    }
    bool see_through = c->pmod & PMOD_MESH || (c->pmod & HALF_CLEAR) == HALF_CLEAR;
    glPolyFmt(POLY_ALPHA(see_through ? 15 : 31) | POLY_CULL_NONE | POLY_ID(see_through ? 1 : 0));
    GFX_TEX_FORMAT = t ? t->param | (c->pmod & PMOD_SOLID ? 0 : 1u << 29) : 0;
    GFX_PAL_FORMAT = (uint32_t)palette >> 4;
    glBegin(GL_QUADS);
    for (unsigned k = 0; k < 4; k++) {
        uint32_t light = g ? be16(g + 2 * k) : 0x4210;
        GFX_COLOR = t ? twice(light) : g ? shaded(c->colr, light) : c->colr & 0x7FFFu;
        if (t) {
            bool right = (k == 1 || k == 2) != (c->ctrl >> 4 & 1), low = (k >= 2) != (c->ctrl >> 5 & 1);
            GFX_TEX_COORD = TEXTURE_PACK(right ? w << 4 : 0, low ? h << 4 : 0);
        }
        glVertex3v16(xy[2 * k], xy[2 * k + 1], (v16)z);
    }
    return true;
}

unsigned front_gx_draw(const struct vdp1_cmd *cmds, unsigned n)
{
    unsigned missing = 0;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrthof32(0, SAT_W, SAT_H, 0, -4096, 4096);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    for (unsigned i = 0; i < n; i++)
        missing += !draw_one(&cmds[i], (int)i);
    glFlush(GL_TRANS_MANUALSORT);
    return missing;
}
