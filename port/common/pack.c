#include "pack.h"

#include <stdlib.h>
#include <string.h>

/* The free space of a page as the largest free rectangles, which overlap ("MaxRects"). */
struct space { uint16_t x, y, w, h; };
enum { SPACES = 512, SMALLEST = 9 };       /* nothing narrower than a cell and its edge is packed */
static struct space spaces[SPACES];
static unsigned n_spaces;

static int widest_first(const void *a, const void *b)
{
    const struct pack_rect *x = a, *y = b;
    if (x->w != y->w)
        return y->w - x->w;
    return x->h != y->h ? y->h - x->h : x->id - y->id;
}

/* Is b all inside a? */
static int inside(const struct space *a, const struct space *b)
{
    return b->x >= a->x && b->y >= a->y && b->x + b->w <= a->x + a->w && b->y + b->h <= a->y + a->h;
}

static void add_space(unsigned x, unsigned y, unsigned w, unsigned h)
{
    struct space s = { (uint16_t)x, (uint16_t)y, (uint16_t)w, (uint16_t)h };
    if (w < SMALLEST || h < SMALLEST)
        return;
    for (unsigned i = 0; i < n_spaces; i++) {
        if (inside(&spaces[i], &s))
            return;
        if (inside(&s, &spaces[i]))
            spaces[i--] = spaces[--n_spaces];
    }
    if (n_spaces < SPACES)
        spaces[n_spaces++] = s;
}

/* Cuts r out of every space it touches. */
static void take(const struct pack_rect *r)
{
    static struct space cut[SPACES];
    unsigned n = 0, x1 = r->x + r->w, y1 = r->y + r->h;
    for (unsigned i = 0; i < n_spaces; i++) {
        struct space s = spaces[i];
        if (r->x < s.x + s.w && x1 > s.x && r->y < s.y + s.h && y1 > s.y) {
            cut[n++] = s;
            spaces[i--] = spaces[--n_spaces];
        }
    }
    for (unsigned i = 0; i < n; i++) {
        struct space s = cut[i];
        if (r->x > s.x)
            add_space(s.x, s.y, r->x - s.x, s.h);
        if (x1 < (unsigned)s.x + s.w)
            add_space(x1, s.y, s.x + s.w - x1, s.h);
        if (r->y > s.y)
            add_space(s.x, s.y, s.w, r->y - s.y);
        if (y1 < (unsigned)s.y + s.h)
            add_space(s.x, y1, s.w, s.y + s.h - y1);
    }
}

/* Into the space with the least height to spare, then the least width, then the first. */
static int place(struct pack_rect *r)
{
    const struct space *best = NULL;
    uint32_t least = UINT32_MAX;
    for (const struct space *s = spaces; s < spaces + n_spaces; s++) {
        if (s->w < r->w || s->h < r->h)
            continue;
        uint32_t spare = (uint32_t)(s->h - r->h) << 16 | (uint32_t)(s->w - r->w);
        if (spare < least || (spare == least && (s->y < best->y || (s->y == best->y && s->x < best->x)))) {
            least = spare;
            best = s;
        }
    }
    if (!best)
        return 0;
    r->x = best->x;
    r->y = best->y;
    take(r);
    return 1;
}

unsigned pack_rects(struct pack_rect *rects, unsigned n, const struct pack_page *pages, unsigned n_pages)
{
    unsigned left = n;
    qsort(rects, n, sizeof *rects, widest_first);
    for (unsigned i = 0; i < n; i++)
        rects[i].page = -1;
    for (unsigned p = 0; p < n_pages && left; p++) {
        spaces[0] = (struct space){ 0, 0, pages[p].w, pages[p].h };
        n_spaces = 1;
        for (unsigned i = 0; i < n; i++)
            if (rects[i].page < 0 && place(&rects[i])) {
                rects[i].page = (int16_t)p;
                left--;
            }
    }
    return left;
}
