#include "front_shrink.h"

#include <string.h>

/* A new dot is 11/8 of a 352 picture's across and 7/6 down, so all weights are whole:
 * 11 parts across (8 to a dot, or 4 of a 704 picture's) by 7 down (6 to a line). */
enum { PARTS_X = 11, PARTS_Y = 7, LINE_PARTS = 6, ALL = PARTS_X * PARTS_Y };

struct sum { uint16_t r, g, b, n; };

static void add_line(struct sum *sums, const uint16_t *line, unsigned width, unsigned x0, unsigned x1, unsigned from,
                     unsigned weight)
{
    unsigned dot_parts = width == 704 ? 4 : 8;
    unsigned at = x0 * PARTS_X, left = dot_parts - at % dot_parts;
    const uint16_t *p = line + at / dot_parts - from;
    for (unsigned x = x0; x < x1; x++, sums++)
        for (unsigned need = PARTS_X; need;) {
            unsigned take = left < need ? left : need, c = *p;
            if (c & 0x8000) {
                unsigned k = take * weight;
                sums->r = (uint16_t)(sums->r + (c & 31) * k);
                sums->g = (uint16_t)(sums->g + (c >> 5 & 31) * k);
                sums->b = (uint16_t)(sums->b + (c >> 10 & 31) * k);
                sums->n = (uint16_t)(sums->n + k);
            }
            need -= take;
            left -= take;
            if (!left) {
                left = dot_parts;
                p++;
            }
        }
}

static uint16_t mean(const struct sum *s)
{
    if (s->n * 2 < ALL)
        return 0;
    if (s->n == ALL) {                  /* most of them: 1/77 as 27236/2^21, exact here */
        enum { HALF = ALL / 2, INVERSE = 27236 };
        return (uint16_t)(0x8000 | (s->r + HALF) * INVERSE >> 21 | ((s->g + HALF) * INVERSE >> 21) << 5 |
                          ((s->b + HALF) * INVERSE >> 21) << 10);
    }
    unsigned half = s->n / 2u;
    return (uint16_t)(0x8000 | (s->r + half) / s->n | (s->g + half) / s->n << 5 | (s->b + half) / s->n << 10);
}

void front_shrink(shrink_line_fn line, const void *picture, unsigned width,
                  unsigned x0, unsigned y0, unsigned x1, unsigned y1, uint16_t *to)
{
    uint16_t dots[704 + 1];
    struct sum sums[SHRINK_W];
    unsigned parts = width == 704 ? 4 : 8;
    unsigned from = x0 * PARTS_X / parts, end = (x1 * PARTS_X + parts - 1) / parts;
    unsigned loaded = ~0u;
    dots[end - from] = 0;
    for (unsigned y = y0; y < y1; y++) {
        memset(sums, 0, (x1 - x0) * sizeof *sums);
        for (unsigned part = y * PARTS_Y, need = PARTS_Y; need;) {
            unsigned at = part / LINE_PARTS, take = LINE_PARTS - part % LINE_PARTS;
            if (take > need)
                take = need;
            if (at != loaded)
                line(picture, from, at, end - from, dots);
            loaded = at;
            add_line(sums, dots, width, x0, x1, from, take);
            part += take;
            need -= take;
        }
        for (unsigned x = x0; x < x1; x++)
            to[y * SHRINK_W + x] = mean(&sums[x - x0]);
    }
}

struct shrink_rect front_shrink_rect(unsigned width, unsigned x, unsigned y, unsigned w, unsigned h)
{
    unsigned parts = width == 704 ? 4 : 8;
    struct shrink_rect r = { x * parts / PARTS_X, y * LINE_PARTS / PARTS_Y,
                             ((x + w) * parts + PARTS_X - 1) / PARTS_X, ((y + h) * LINE_PARTS + PARTS_Y - 1) / PARTS_Y };
    r.x1 = r.x1 < SHRINK_W ? r.x1 : SHRINK_W;
    r.y1 = r.y1 < SHRINK_H ? r.y1 : SHRINK_H;
    return r;
}
