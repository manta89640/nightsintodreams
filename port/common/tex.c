/* asm/game/0601EBA8.s (tex_init_tables, tex_load_list), vdp_rgb555_lerp */
#include "tex.h"

#include <string.h>

#include "be.h"
#include "mtx.h"

#define MODEL_LISTS  0x06011B94u /* D_06011B94 */
#define SPRITE_LISTS 0x06012E00u /* D_06012E00 */
#define GRD_TILES    0x0020000Cu /* a landscape's tile table, as GRD*.BIN loads */

static uint32_t rd32(const struct tex_state *t, uint32_t a)
{
    const uint8_t *p = gmem_at(t->mem, a, 4);
    return p ? be32(p) : 0xFFFFFFFFu;
}

static uint16_t rd16(const struct tex_state *t, uint32_t a)
{
    const uint8_t *p = gmem_at(t->mem, a, 2);
    return p ? be16(p) : 0;
}

/* One 5-bit channel (mask) of a, fraction f (16.16) of the way to b. */
static uint16_t channel(uint16_t a, uint16_t b, uint16_t mask, int32_t f)
{
    int32_t c = a & mask;
    int32_t d = (int32_t)(b & mask) - c;
    return (uint16_t)(math_mul_hi(f, (int32_t)((uint32_t)d << 16)) + c);
}

/* vdp_rgb555_lerp: t/256 of the way from a to b; red is not masked. */
uint16_t tex_lerp(uint16_t a, uint16_t b, int32_t t)
{
    a &= 0x7FFF;
    b &= 0x7FFF;
    int32_t f = t << 8;
    return (uint16_t)(0x8000u | (channel(a, b, 0x7C00, f) & 0x7C00u) |
                      (channel(a, b, 0x03E0, f) & 0x03E0u) | channel(a, b, 0x001F, f));
}

/* (flags & 0xFF) strips of (size >> 8) x (size & 0xFF) longwords, then the
 * next pixels start 32-byte aligned. */
static void copy_pixels(struct tex_state *t, uint32_t src, uint16_t size, uint8_t strips)
{
    uint32_t longs = (uint32_t)strips * (size >> 8) * (size & 0xFFu);
    if (!longs) {
        return;
    }
    const uint8_t *p = gmem_at(t->mem, src, longs * 4u);
    if (p && t->vram && t->pix_ofs <= TEX_VRAM_SIZE && longs * 4u <= TEX_VRAM_SIZE - t->pix_ofs) {
        memcpy(t->vram + t->pix_ofs, p, longs * 4u);
    }
    t->pix_ofs = (t->pix_ofs + longs * 4u + 31u) & ~31u;
}

/* Eight 16-colour tables. vdp1_build_fog_cluts with strength 0xC000
 * and tex_load_list's default fade both step by 24/256 per level. */
static void build_clut(uint8_t *dst, const uint8_t *src, uint16_t target, int blend, int no_fog)
{
    for (unsigned c = 0; c < 16; c++) {
        uint16_t a = be16(src + 2u * c);
        uint16_t b = blend ? be16(src + 32u + 2u * c) : target;
        for (unsigned lv = 0; lv < 8; lv++) {
            uint16_t col = no_fog ? (uint16_t)(a | 0x8000u)
                                  : tex_lerp(a, b, lv * (blend ? 32 : 24));
            unsigned off = 32u * lv + 2u * c;
            dst[off] = (uint8_t)(col >> 8);
            dst[off + 1] = (uint8_t)col;
        }
    }
}

/* Each 16-colour table becomes 8, one per fog level. Resolve each
 * source palette once, before the inner loop over colours and levels. */
static void upload_clut(struct tex_state *t, uint32_t pal, unsigned count)
{
    int blend = (pal & 0x40000000u) != 0;
    int no_fog = (pal & 0x20000000u) != 0;
    uint16_t target = (pal & 0x08000000u) ? 0 : t->fade_target;
    pal &= 0x07FFFFFFu;
    for (unsigned n = 0; n < count; n++, pal += 32u) {
        const uint8_t *src = gmem_at(t->mem, pal, blend ? 64u : 32u);
        if (src && t->vram && t->clut_ofs <= TEX_VRAM_SIZE - 256u) {
            build_clut(t->vram + t->clut_ofs, src, target, blend, no_fog);
        }
        t->clut_ofs += 256u;
    }
}

void tex_load_list(struct tex_state *t, uint32_t list, struct tex_entry *table,
                   unsigned *n, unsigned max)
{
    for (; *n < max; list += 4u) {
        uint32_t sub = rd32(t, list);
        if ((int32_t)sub < 0) {
            return;
        }
        while (*n < max) {
            uint32_t src = rd32(t, sub);
            sub += 4u;
            if (src == 0) {                  /* a reserved id */
                (*n)++;
                continue;
            }
            if (src == 0xFFFFFFFFu) {
                break;
            }
            struct tex_entry *e = &table[*n];
            if ((int32_t)src < 0) {          /* a landscape tile */
                uint32_t g = GRD_TILES + rd32(t, sub) * 4u;
                sub += 4u;
                e->colr = rd16(t, g);
                e->srca = e->pad = rd16(t, g + 2u);
                e->size = 0x0318;
                (*n)++;
                continue;
            }
            uint32_t pal = rd32(t, sub);
            sub += 4u;
            if ((int32_t)pal < 0) {          /* a colour bank */
                e->colr = (uint16_t)(pal & 0x7FFFFFFFu);
            } else if (pal & 0x10000000u) {  /* an animation frame: VRAM only */
                if (t->n_frames < TEX_FRAMES_MAX) {
                    t->frames[t->n_frames] = (uint16_t)(t->pix_ofs >> 3);
                    t->frame_size[t->n_frames] = rd16(t, sub);
                }
                t->n_frames++;
                copy_pixels(t, src, rd16(t, sub), (uint8_t)rd16(t, sub + 2u));
                sub += 4u;
                continue;
            } else if (pal < 0x10000u) {      /* the colours of an earlier entry */
                e->colr = (*n >= pal) ? table[*n - pal].colr : 0;
            } else {
                e->colr = (uint16_t)(t->clut_ofs >> 3);
                upload_clut(t, pal, (rd16(t, sub + 2u) >> 8) + 1u);
            }

            if (src & 0x40000000u) {         /* the previous entry's pixels */
                const struct tex_entry *prev = *n ? &table[*n - 1] : e;
                e->srca = e->pad = prev->srca;
                e->size = prev->size;
            } else {
                e->srca = e->pad = (uint16_t)(t->pix_ofs >> 3);
                e->size = rd16(t, sub);
                copy_pixels(t, src, e->size, (uint8_t)rd16(t, sub + 2u));
            }
            sub += 4u;
            (*n)++;
        }
    }
}

void tex_boot(struct tex_state *t, uint8_t *vram, const struct gmem *mem, uint16_t fade_target)
{
    memset(t, 0, sizeof(*t));
    t->vram = vram;
    t->mem = mem;
    t->fade_target = fade_target;
    t->pix_ofs = 0x19800;
    t->clut_ofs = 0x10000;
    tex_load_list(t, MODEL_LISTS, t->model, &t->n_model, TEX_MODEL_MAX);
    tex_load_list(t, SPRITE_LISTS, t->sprite, &t->n_sprite, TEX_SPRITE_MAX);
    t->boot_models = t->n_model;
    t->boot_frames = t->n_frames;
}

/* func_0601ECE8, called by the title timer before the demo movie.
 * The three descriptors and their VRAM space precede every stage list. */
void tex_load_dream_name(struct tex_state *t, uint8_t stage)
{
    uint32_t list = rd32(t, 0x06011B6Cu + (stage >> 1) * 4u);
    tex_load_list(t, list, t->sprite, &t->n_sprite, TEX_SPRITE_MAX);
}

/* tex_load_stage (0x0601EBA8). The model list advances both VRAM
 * cursors before the sprite list, even if only sprites will be drawn. */
/* 060114EC. Each entry names a source and a number of four-colour
 * Gouraud tables. The destination is in 8-byte units relative to C000.
 * FFFF continues the preceding block, F800..FFFE are negative offsets. */
void tex_load_shading(struct tex_state *t, uint8_t stage)
{
    t->palace_shading = 0;
    if (!t->vram) return;
    uint32_t dst = 0;
    for (uint32_t addr = rd32(t, 0x06011A64u + stage*4); ; addr += 8) {
        const uint8_t *entry = gmem_at(t->mem, addr, 8);
        if (!entry || (int32_t)be32(entry) < 0) return;
        unsigned offset = be16(entry+4), size = be16(entry+6)*8;
        if (offset != 0xFFFF)
            dst = 0xC000 + (offset >= 0xF800 ? (int16_t)offset : (int)offset)*8;
        const uint8_t *src = gmem_at(t->mem, be32(entry), size);
        if (!src || !dst || dst + size > TEX_VRAM_SIZE) return;
        memcpy(t->vram + dst, src, size);
        dst += size;
    }
}

/* The DS can only darken a texel by modulation. Pre-light a second
 * palette by eight levels to leave room for bright Gouraud corners.
 * For each channel and shade choose the least-squares multiplier
 * sum(lit * target) / sum(lit * lit), ignoring transparent entry 0.
 * The target is the Saturn's saturated additive result. */
void tex_highlight(const uint8_t *palette, uint16_t lit[16], struct tex_gains *gains)
{
    memset(lit, 0, 16*sizeof(*lit));
    for (unsigned c = 0; c < 3; ++c) {
        unsigned shift = 5*c;
        unsigned sum[32] = {0}, norm = 0;
        for (unsigned i = 0; i < 16; ++i) {
            int base = (be16(palette + i*2) >> shift) & 31;
            int bright = base < 24 ? base + 8 : 31;
            lit[i] |= bright << shift;
            if (!i) continue;
            norm += bright * bright;
            for (int g = 0; g < 32; ++g) {
                int target = base + g - 16;
                sum[g] += bright * (target < 0 ? 0 : target > 31 ? 31 : target);
            }
        }
        for (unsigned g = 0; g < 32; ++g) {
            unsigned gain = (31*sum[g] + norm/2) / norm;
            gains->channel[c][g] = gain > 31 ? 31 : gain;
        }
    }
}

/* func_0603E270 */
void tex_palace_shading(struct tex_state *t, unsigned tick, unsigned row)
{
    if (!t->vram || row > 4) return;
    uint32_t src = rd32(t, 0x0603E240 + 8*row + ((tick & 8) ? 0 : 4));
    const uint8_t *palace = src != t->palace_shading ? gmem_at(t->mem, src, 0x3C8) : NULL;
    if (palace) {
        memcpy(t->vram + 0xD0F8, palace, 0x3C8);
        t->palace_shading = src;
    }
}

/* 0603D336: the star ring's lights pulse. */
void tex_animate_shading(struct tex_state *t, unsigned tick)
{
    if (!t->vram) return;
    int32_t sn, cs;
    math_sincos(tick * 0x2000, &sn, &cs);
    uint16_t colour = tex_lerp(0x2108, 0x7FFF, (sn + 0x4000) >> 7);
    for (unsigned j = 0; j < 8; j += 2) {
        t->vram[0xD828+j] = colour >> 8;
        t->vram[0xD829+j] = colour;
        t->vram[0xD830+j] = 0x03;
        t->vram[0xD831+j] = 0xFF;
    }
    /* 0603D4D6 pulses only the two opposing corners. */
    math_sincos(tick * 0x400, &sn, &cs);
    colour = tex_lerp(0x03E0, 0x7FFF, (sn + 0x4000) >> 7);
    t->vram[0xD818] = t->vram[0xD81C] = colour >> 8;
    t->vram[0xD819] = t->vram[0xD81D] = colour;
}

void tex_load_stage(struct tex_state *t, uint8_t stage, uint16_t fade_target)
{
    t->fade_target = fade_target;
    tex_load_list(t, rd32(t, 0x06011AECu + stage * 4u), t->model, &t->n_model, TEX_MODEL_MAX);
    tex_load_list(t, rd32(t, 0x06011B2Cu + stage * 4u), t->sprite, &t->n_sprite, TEX_SPRITE_MAX);

    /* D_060934B0 in PCOMH. Precompute the whole cycle while loading. */
    const uint8_t *pal = gmem_at(t->mem, 0x060934B0u, CHIP_PALETTES * 32);
    if (pal && t->vram) {
        for (unsigned i = 0; i < CHIP_PALETTES; i++) {
            build_clut(t->chip_pal[i], pal + i * 32, fade_target, 0, 0);
        }
    }
}

void tex_animate_chips(struct tex_state *t, uint32_t tick)
{
    if ((tick & 3u) || !t->vram || t->n_sprite < CHIP_TEX_ID) {
        return;
    }
    uint32_t dst = t->sprite[CHIP_TEX_ID - 1].colr * 8u;
    if (dst < 0x10000u || dst + 256u > t->clut_ofs || dst + 256u > TEX_VRAM_SIZE) {
        return;
    }
    t->chip_phase = (t->chip_phase + 1u) % (2 * CHIP_PALETTES);
    memcpy(t->vram + dst, t->chip_pal[t->chip_phase >> 1], 256);
}

void tex_set_palette(struct tex_state *t, unsigned model, const uint16_t colours[16])
{
    if (model < t->n_model)
        tex_set_colours(t, t->model[model].colr, colours);
}

void tex_set_colours(struct tex_state *t, uint16_t colr, const uint16_t colours[16])
{
    uint32_t dst = colr * 8u;
    if (!t->vram || dst < 0x10000u || dst + 256u > t->clut_ofs || dst + 256u > TEX_VRAM_SIZE)
        return;
    uint8_t raw[32];
    for (int i = 0; i < 16; i++) {
        raw[2 * i] = (uint8_t)(colours[i] >> 8);
        raw[2 * i + 1] = (uint8_t)colours[i];
    }
    build_clut(t->vram + dst, raw, t->fade_target, 0, 0);
    t->changed_palette[t->palette_changes++ % TEX_CHANGES] = colr;
}
