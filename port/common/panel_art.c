#include "panel_art.h"

#include <stdlib.h>
#include <string.h>

#include "be.h"
#include "front_shrink.h"
#include "gmem.h"

#define NIGHTS_BASE   0x06004000u
#define SELECTH_BASE  0x06080000u
#define DREAM_NAMES   0x06011B6Cu   /* a list a dream: its pieces are {dots, colours, size} */

/* In PLTEX.BIN */
#define LETTERS       0x1359Cu      /* 4-bit cells, two to a letter */
#define LETTER_COLOURS 0x11634u

/* In SELECT.BIN; the cells are SELECT_S.BIN */
#define SKY_MAP       0x40u
#define SKY_COLOURS   0x800u
enum { SKY_MAP_W = 32, SKY_CELL = 16, SKY_CELL_BYTES = 256, SKY_SRC_W = 352 };
#define FLIP_X 0x400u
#define FLIP_Y 0x800u

unsigned panel_letter(char c)
{
    static const char marks[] = "&\"'.,:+-!x~*^|?";      /* x: times, ^: a star, |: a dot in the middle */
    if (c >= '0' && c <= '9')
        return 1u + (unsigned)(c - '0');
    if (c >= 'A' && c <= 'Z')
        return 11u + (unsigned)(c - 'A');
    const char *at = c ? strchr(marks, c) : NULL;
    return at ? 37u + (unsigned)(at - marks) : 0;
}

/* ---- the sky --------------------------------------------------------------- */

static void sky_line(const void *picture, unsigned x, unsigned y, unsigned n, uint16_t *line)
{
    const struct panel_files *f = picture;
    for (unsigned end = x + n; x < end; x++, line++) {
        unsigned name = be16(f->select.p + SKY_MAP + 2 * (y / SKY_CELL * SKY_MAP_W + x / SKY_CELL));
        unsigned u = x % SKY_CELL, v = y % SKY_CELL;
        if (name & FLIP_X)
            u = SKY_CELL - 1 - u;
        if (name & FLIP_Y)
            v = SKY_CELL - 1 - v;
        /* four cells of 8x8 */
        size_t at = (size_t)(name & 0x3FF) * (SKY_CELL_BYTES / 2) + (v / 8 * 2 + u / 8) * 64 + v % 8 * 8 + u % 8;
        unsigned dot = at < f->select_s.size ? f->select_s.p[at] : 0;
        *line = (uint16_t)(0x8000u | be16(f->select.p + SKY_COLOURS + 2 * dot));
    }
}

static bool read_sky(struct panel_art *art, const struct panel_files *files)
{
    enum { LIGHTEST = 26 };         /* of red, green and blue together: a menu's sky is dark */
    if (files->select.size < SKY_COLOURS + 512 || !files->select_s.size)
        return false;
    uint16_t *small = malloc(sizeof *small * PANEL_W * PANEL_H);
    if (!small)
        return false;
    front_shrink(sky_line, files, SKY_SRC_W, 0, 0, PANEL_W, PANEL_H, small);
    for (unsigned i = 0; i < PANEL_W * PANEL_H; i++) {
        unsigned c = small[i], light = (c & 31) + (c >> 5 & 31) + (c >> 10 & 31);
        art->cloud[i / PANEL_W][i % PANEL_W] = (uint8_t)(light < LIGHTEST ? light * 255 / LIGHTEST : 255);
    }
    free(small);
    return true;
}

/* ---- the names ------------------------------------------------------------- */

static bool read_piece(const struct gmem *mem, uint32_t entry, uint8_t *dots, size_t room, uint16_t colours[16],
                       uint8_t *w, uint8_t *h)
{
    const uint8_t *e = gmem_at(mem, entry, 12);
    if (!e)
        return false;
    *w = (uint8_t)((e[8] & 63) * 8);
    *h = e[9];
    size_t n = (size_t)*w * *h / 2;
    const uint8_t *from = gmem_at(mem, be32(e), (uint32_t)n), *c = gmem_at(mem, be32(e + 4), 32);
    if (!from || !c || n > room)
        return false;
    memcpy(dots, from, n);
    for (unsigned i = 0; i < 16; i++)
        colours[i] = be16(c + 2 * i) & 0x7FFF;
    return true;
}

static bool read_names(struct panel_art *art, const struct panel_files *files)
{
    struct gmem mem = { 0 };
    gmem_add(&mem, NIGHTS_BASE, files->nights.p, (uint32_t)files->nights.size);
    gmem_add(&mem, SELECTH_BASE, files->selecth.p, (uint32_t)files->selecth.size);
    for (unsigned i = 0; i < PANEL_DREAMS; i++) {
        const uint8_t *list = gmem_at(&mem, DREAM_NAMES + 4 * i, 4);
        const uint8_t *pieces = list ? gmem_at(&mem, be32(list), 4) : NULL;
        if (!pieces)
            return false;
        /* the name, a mark, its shadow's colours and size, then the line */
        struct panel_name *n = &art->name[i];
        struct panel_line *l = &art->line[i];
        if (!read_piece(&mem, be32(pieces), n->dots, sizeof n->dots, n->colours, &n->w, &n->h) ||
            !read_piece(&mem, be32(pieces) + 24, l->dots, sizeof l->dots, l->colours, &l->w, &l->h))
            return false;
    }
    return true;
}

bool panel_art_read(struct panel_art *art, const struct panel_files *files)
{
    memset(art, 0, sizeof *art);
    if (!files->pltex.p || !files->nights.p || !files->selecth.p || !files->select.p || !files->select_s.p ||
        files->pltex.size < LETTERS + sizeof art->letters)
        return false;
    memcpy(art->letters, files->pltex.p + LETTERS, sizeof art->letters);
    for (unsigned i = 0; i < 16; i++)
        art->letter_colours[i] = be16(files->pltex.p + LETTER_COLOURS + 2 * i) & 0x7FFF;
    return read_names(art, files) && read_sky(art, files);
}
