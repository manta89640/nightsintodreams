/* asm/game/0601EBA8.s (tex_init_tables, tex_load_list), vdp_rgb555_lerp */
#include "tex.h"

#include <string.h>

#include "be.h"
#include "mtx.h"

#define MODEL_LISTS  0x06011B94u /* D_06011B94 */
#define SPRITE_LISTS 0x06012E00u /* D_06012E00 */
#define STAGE_MODEL_LISTS  0x06011AECu /* D_06011AEC: per stage */
#define STAGE_SPRITE_LISTS 0x06011B2Cu /* D_06011B2C */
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

static void wr16(struct tex_state *t, uint32_t ofs, uint16_t v)
{
    if (t->vram && ofs + 2u <= TEX_VRAM_SIZE) {
        t->vram[ofs] = (uint8_t)(v >> 8);
        t->vram[ofs + 1] = (uint8_t)v;
    }
}

/* One 5-bit channel (mask) of a, fraction f (16.16) of the way to b. */
static uint16_t channel(uint16_t a, uint16_t b, uint16_t mask, int32_t f)
{
    int32_t c = a & mask;
    int32_t d = (int32_t)(b & mask) - c;
    return (uint16_t)(math_mul_hi(f, (int32_t)((uint32_t)d << 16)) + c);
}

/* vdp_rgb555_lerp: t/256 of the way from a to b; red is not masked. */
static uint16_t rgb555_lerp(uint16_t a, uint16_t b, int32_t t)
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
    if (p && t->vram && t->pix_ofs + longs * 4u <= TEX_VRAM_SIZE) {
        memcpy(t->vram + t->pix_ofs, p, longs * 4u);
    }
    t->pix_ofs = (t->pix_ofs + longs * 4u + 31u) & ~31u;
}

/* Each 16-colour table becomes 8, one per fog level. */
static void upload_clut(struct tex_state *t, uint32_t pal, unsigned count)
{
    if (pal & 0x40000000u) {             /* toward the next table */
        pal &= ~0x40000000u;
        for (unsigned n = 0; n < count; n++, pal += 32u) {
            for (int32_t lv = 0; lv < 256; lv += 32) {
                for (unsigned c = 0; c < 16; c++, t->clut_ofs += 2u) {
                    wr16(t, t->clut_ofs, rgb555_lerp(rd16(t, pal + c * 2u), rd16(t, pal + 32u + c * 2u), lv));
                }
            }
        }
        return;
    }
    if (pal & 0x20000000u) {             /* no fog */
        pal &= ~0x20000000u;
        for (unsigned n = 0; n < count; n++, pal += 32u) {
            for (unsigned lv = 0; lv < 8; lv++) {
                for (unsigned c = 0; c < 16; c++, t->clut_ofs += 2u) {
                    wr16(t, t->clut_ofs, (uint16_t)(rd16(t, pal + c * 2u) | 0x8000u));
                }
            }
        }
        return;
    }
    uint16_t target = t->fade_target;    /* toward the fade colour, or black */
    if (pal & 0x08000000u) {
        pal &= 0x07FFFFFFu;
        target = 0;
    }
    for (unsigned n = 0; n < count; n++, pal += 32u) {
        for (int32_t lv = 0; lv < 8 * 24; lv += 24) {
            for (unsigned c = 0; c < 16; c++, t->clut_ofs += 2u) {
                wr16(t, t->clut_ofs, rgb555_lerp(rd16(t, pal + c * 2u), target, lv));
            }
        }
    }
}

void tex_load_list(struct tex_state *t, uint32_t list, struct tex_entry *table,
                   unsigned *n, unsigned max)
{
    static struct tex_entry spare;
    for (;; list += 4u) {
        uint32_t sub = rd32(t, list);
        if ((int32_t)sub < 0) {
            return;
        }
        for (;;) {
            uint32_t src = rd32(t, sub);
            sub += 4u;
            if (src == 0) {                  /* a reserved id */
                (*n)++;
                continue;
            }
            if (src == 0xFFFFFFFFu) {
                break;
            }
            struct tex_entry *e = *n < max ? &table[*n] : &spare;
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
                e->colr = (*n >= pal && *n - pal < max) ? table[*n - pal].colr : 0;
            } else {
                e->colr = (uint16_t)(t->clut_ofs >> 3);
                upload_clut(t, pal, (unsigned)((int8_t)(rd16(t, sub + 2u) >> 8) + 1));
            }

            if (src & 0x40000000u) {         /* the previous entry's pixels */
                const struct tex_entry *prev = (*n > 0 && *n - 1 < max) ? &table[*n - 1] : &spare;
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
}

void tex_load_stage(struct tex_state *t, const struct gmem *mem, uint8_t stage)
{
    const struct gmem *was = t->mem;
    t->mem = mem;
    tex_load_list(t, rd32(t, STAGE_MODEL_LISTS + stage * 4u), t->model, &t->n_model, TEX_MODEL_MAX);
    tex_load_list(t, rd32(t, STAGE_SPRITE_LISTS + stage * 4u), t->sprite, &t->n_sprite,
                  TEX_SPRITE_MAX);
    t->mem = was;
}

void tex_fog_cluts(struct tex_state *t, uint16_t colr, uint32_t src, unsigned count)
{
    uint32_t ofs = (uint32_t)colr * 8u;
    for (unsigned n = 0; n < count; n++, src += 32u) {
        for (int32_t lv = 0; lv < 8 * 24; lv += 24) {
            for (unsigned c = 0; c < 16; c++, ofs += 2u) {
                wr16(t, ofs, rgb555_lerp(rd16(t, src + c * 2u), t->fade_target, lv));
            }
        }
    }
    if (count) {
        uint32_t lo = (uint32_t)colr * 8u;
        if (t->clut_dirty_lo == t->clut_dirty_hi || lo < t->clut_dirty_lo) {
            t->clut_dirty_lo = lo;
        }
        if (ofs > t->clut_dirty_hi) {
            t->clut_dirty_hi = ofs;
        }
    }
}
