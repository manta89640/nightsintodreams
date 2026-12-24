#include "front_bg.h"

#include <string.h>

#include "be.h"

#define DEFAULT_REGS 0x0602D178u         /* vdp2_shadow_defaults */
#define TABLE_FIRST  82u                 /* bytes from RAMCTL on, and from PRISA on */
#define TABLE_SECOND 32u

uint16_t front_bg_reg(const struct front_bg *bg, unsigned reg)
{
    return be16(bg->regs + reg);
}

void front_bg_set(struct front_bg *bg, unsigned reg, uint16_t value)
{
    store_be16(bg->regs + reg, value);
}

bool front_bg_regs(struct front_bg *bg, const struct gmem *mem, uint32_t table)
{
    const uint8_t *defaults = gmem_at(mem, DEFAULT_REGS, FRONT_REGS_SIZE);
    const uint8_t *own = gmem_at(mem, table, TABLE_FIRST + TABLE_SECOND);
    if (!defaults || !own)
        return false;
    memcpy(bg->regs, defaults, FRONT_REGS_SIZE);
    memcpy(bg->regs + VDP2_RAMCTL, own, TABLE_FIRST);
    memcpy(bg->regs + VDP2_PRISA, own + TABLE_FIRST, TABLE_SECOND);
    return true;
}

bool front_bg_upload(struct front_bg *bg, const struct gmem *mem, uint32_t list)
{
    for (unsigned colours = 0; colours < 2;) {
        const uint8_t *e = gmem_at(mem, list, 4);
        if (!e)
            return false;
        if (be32(e) & 0x80000000u) {
            colours++;
            list += 4;
            continue;
        }
        e = gmem_at(mem, list, 12);
        if (!e)
            return false;
        uint32_t to = be32(e), from = be32(e + 4), n = be32(e + 8) * (colours ? 2 : 1);
        list += 12;
        const uint8_t *src = gmem_at(mem, from, n);
        uint8_t *dst = NULL;
        if (colours && to >= GAME_CRAM && to - GAME_CRAM + n <= FRONT_CRAM_SIZE)
            dst = bg->cram + (to - GAME_CRAM);
        else if (!colours && to >= GAME_VDP2_VRAM && to - GAME_VDP2_VRAM + n <= FRONT_VRAM_SIZE)
            dst = bg->vram + (to - GAME_VDP2_VRAM);
        else
            continue;
        if (!src)
            return false;
        memcpy(dst, src, n);
        for (uint32_t i = 0; colours && i < n; i += 2)
            dst[i] |= 0x80;
    }
    return true;
}

void front_bg_fill_page(struct front_bg *bg, uint32_t at, const uint8_t *names, unsigned base,
                        unsigned w, unsigned h)
{
    enum { SIDE = 32 };
    if (at + SIDE * SIDE * 2 > FRONT_VRAM_SIZE)
        return;
    uint8_t *to = bg->vram + at;
    for (unsigned y = 0; y < SIDE; y++)
        for (unsigned x = 0; x < SIDE; x++, to += 2)
            store_be16(to, (uint16_t)(be16(names + 2 * ((y % h) * w + x % w)) + base));
}

/* How one of NBG0-3 is laid out. All of these screens have one-word pattern names. */
struct screen {
    unsigned cell;                       /* dots a side of what a pattern name shows: 8 or 16 */
    bool bpp8, flips, opaque;
    unsigned extra;                      /* the character number's bits from PNCNx */
    unsigned extra_pal;
    unsigned plane_w, plane_h, page_bytes;   /* planes in pages */
    unsigned map[4];
    unsigned scroll_x, scroll_y;
};

static struct screen screen_format(const struct front_bg *bg, unsigned n)
{
    struct screen s;
    unsigned ctl = front_bg_reg(bg, VDP2_CHCTLA + (n & 2)) >> (n & 1 ? 8 : 0);
    unsigned pnc = front_bg_reg(bg, VDP2_PNCN0 + 2 * n), plsz = front_bg_reg(bg, VDP2_PLSZ) >> (2 * n) & 3;
    unsigned high = (front_bg_reg(bg, VDP2_MPOFN) >> (4 * n) & 7) << 6;
    /* NBG2 and NBG3's controls are four bits apart, and have no other colour depths. */
    if (n >= 2)
        ctl = front_bg_reg(bg, VDP2_CHCTLA + 2) >> (n == 3 ? 4 : 0);
    s.cell = ctl & 1 ? 16 : 8;
    s.bpp8 = n < 2 ? (ctl >> 4 & 3) == 1 : ctl >> 1 & 1;
    s.flips = !(pnc & 0x4000);
    s.opaque = front_bg_reg(bg, VDP2_BGON) >> (8 + n) & 1;
    s.extra = pnc & 0x1F;
    s.extra_pal = pnc >> 5 & 7;
    s.plane_w = plsz & 1 ? 2 : 1;
    s.plane_h = plsz & 2 ? 2 : 1;
    s.page_bytes = s.cell == 16 ? 0x800 : 0x2000;
    for (unsigned i = 0; i < 4; i++) {
        unsigned two = front_bg_reg(bg, VDP2_MPABN0 + 4 * n + (i & 2));
        s.map[i] = (high | (two >> (i & 1 ? 8 : 0) & 0x3F)) & ~(s.plane_w * s.plane_h - 1);
    }
    /* NBG0 and NBG1's scroll has a fraction, which these screens leave 0. */
    unsigned at = n < 2 ? 0x70 + 0x10 * n : 0x90 + 4 * (n - 2);
    s.scroll_x = front_bg_reg(bg, at) & 0x7FF;
    s.scroll_y = front_bg_reg(bg, at + (n < 2 ? 4 : 2)) & 0x7FF;
    return s;
}

/* A pattern name's character (its first byte) and palette (its first colour). */
struct name { uint32_t chr; unsigned pal; bool hflip, vflip; };

static struct name pattern(const struct front_bg *bg, const struct screen *s, unsigned x, unsigned y)
{
    unsigned w = s->plane_w * 512, h = s->plane_h * 512;
    unsigned plane = (y / h & 1) * 2 + (x / w & 1);
    unsigned page = s->map[plane] + (y % h / 512) * s->plane_w + x % w / 512;
    unsigned across = 512 / s->cell;
    uint32_t at = page * s->page_bytes + ((y & 511) / s->cell * across + (x & 511) / s->cell) * 2;
    unsigned v = be16(bg->vram + (at & (FRONT_VRAM_SIZE - 2)));
    struct name name;
    unsigned num;
    if (s->flips) {
        num = v & 0x3FF;
        name.hflip = v & 0x400;
        name.vflip = v & 0x800;
        num = s->cell == 16 ? num << 2 | (s->extra & 3) | (s->extra & 0x1C) << 10 : num | s->extra << 10;
    } else {
        num = v & 0xFFF;
        name.hflip = name.vflip = false;
        num = s->cell == 16 ? num << 2 | (s->extra & 3) | (s->extra & 0x10) << 10 : num | (s->extra & 0x1C) << 10;
    }
    name.chr = num * 0x20;
    name.pal = s->bpp8 ? (v >> 12 & 7) * 256 : (s->extra_pal << 4 | v >> 12) * 16;
    return name;
}

/* The dots of one row of a pattern: up to 16, unflipped order on screen. */
static void pattern_row(const struct front_bg *bg, const struct screen *s, const struct name *name, unsigned y,
                        uint8_t dots[16])
{
    if (name->vflip)
        y = s->cell - 1 - y;
    unsigned cell_bytes = s->bpp8 ? 64 : 32, row_bytes = cell_bytes / 8;
    for (unsigned half = 0; half < s->cell / 8; half++) {
        uint32_t at = name->chr + (y / 8 * 2 + half) * cell_bytes + (y & 7) * row_bytes;
        const uint8_t *p = bg->vram + (at & (FRONT_VRAM_SIZE - 4));
        for (unsigned i = 0; i < 8; i++)
            dots[half * 8 + i] = s->bpp8 ? p[i] : i & 1 ? p[i / 2] & 15 : p[i / 2] >> 4;
    }
    for (unsigned i = 0; name->hflip && i < s->cell / 2; i++) {
        uint8_t t = dots[i];
        dots[i] = dots[s->cell - 1 - i];
        dots[s->cell - 1 - i] = t;
    }
}

/* Dots into out, or their colours into rgb. */
static void row(const struct front_bg *bg, unsigned n, unsigned x, unsigned y, unsigned count,
                uint8_t *out, uint16_t *rgb)
{
    struct screen s = screen_format(bg, n);
    x += s.scroll_x;
    y += s.scroll_y;
    for (unsigned done = 0; done < count;) {
        struct name name = pattern(bg, &s, x + done, y);
        uint8_t dots[16];
        pattern_row(bg, &s, &name, y & (s.cell - 1), dots);
        for (unsigned i = (x + done) & (s.cell - 1); i < s.cell && done < count; i++, done++) {
            if (out)
                out[done] = dots[i];
            if (rgb)
                rgb[done] = dots[i] || s.opaque ? be16(bg->cram + 2 * ((name.pal + dots[i]) & 0x7FF)) | 0x8000 : 0;
        }
    }
}

void front_bg_row(const struct front_bg *bg, unsigned screen, unsigned x, unsigned y, unsigned n, uint16_t *out)
{
    row(bg, screen, x, y, n, NULL, out);
}

void front_bg_dots(const struct front_bg *bg, unsigned screen, unsigned x, unsigned y, unsigned n, uint8_t *out)
{
    row(bg, screen, x, y, n, out, NULL);
}

uint16_t front_bg_back(const struct front_bg *bg, unsigned y)
{
    uint32_t high = front_bg_reg(bg, VDP2_BKTA), low = front_bg_reg(bg, VDP2_BKTA + 2);
    uint32_t at = ((high & 7) << 16 | low) * 2 + (high & 0x8000 ? y * 2 : 0);
    return be16(bg->vram + (at & (FRONT_VRAM_SIZE - 2))) & 0x7FFF;
}
