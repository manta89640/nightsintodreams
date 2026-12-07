/* Game memory as the port holds it: the files and RAM blocks the game data
 * points into, each at its Saturn address, so pointers baked into the data
 * (model headers, part lists) resolve to host memory. */
#ifndef PORT_COMMON_GMEM_H
#define PORT_COMMON_GMEM_H

#include <stddef.h>
#include <stdint.h>

#define GMEM_MAX_REGIONS 8

struct gmem_region {
    uint32_t base;
    uint32_t size;
    const uint8_t *p;
};

/* Regions are searched in order, so a RAM block inside a file's range (the
 * morph buffers inside 0NIGHTS) must come before the file. */
struct gmem {
    struct gmem_region r[GMEM_MAX_REGIONS];
    unsigned n;
};

static inline void gmem_add(struct gmem *m, uint32_t base, const void *p, uint32_t size)
{
    if (p && m->n < GMEM_MAX_REGIONS) {
        m->r[m->n].base = base;
        m->r[m->n].size = size;
        m->r[m->n].p = (const uint8_t *)p;
        m->n++;
    }
}

/* Host pointer to len bytes at a game address, or NULL. */
static inline const uint8_t *gmem_at(const struct gmem *m, uint32_t addr, uint32_t len)
{
    for (unsigned i = 0; i < m->n; i++) {
        const struct gmem_region *r = &m->r[i];
        if (addr >= r->base && addr - r->base <= r->size && len <= r->size - (addr - r->base)) {
            return r->p + (addr - r->base);
        }
    }
    return NULL;
}

#endif
