#include "asset.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform.h"
#include "prs.h"

static bool is_prs(const char *name)
{
    size_t n = strlen(name);
    return n > 4 && strcmp(name + n - 4, ".PRS") == 0;
}

static uint8_t *read_whole(const char *name, size_t *size)
{
    long n = plat_file_size(name);
    if (n < 0) {
        plat_log("%s: not found\n", name);
        return NULL;
    }
    uint8_t *buf = malloc(n ? (size_t)n : 1);
    if (!buf) {
        plat_log("%s: out of memory (%ld bytes)\n", name, n);
        return NULL;
    }
    if (plat_file_read(name, buf, (size_t)n) != n) {
        plat_log("%s: read failed\n", name);
        free(buf);
        return NULL;
    }
    *size = (size_t)n;
    return buf;
}

uint8_t *asset_load(const char *name, size_t *size)
{
    size_t packed_size;
    uint8_t *packed = read_whole(name, &packed_size);
    if (!packed || !is_prs(name)) {
        if (packed)
            *size = packed_size;
        return packed;
    }

    size_t n;
    uint8_t *out = NULL;
    prs_status_t st = prs_decompressed_size(packed, packed_size, &n);
    if (st == PRS_OK) {
        out = malloc(n ? n : 1);
        if (!out)
            plat_log("%s: out of memory (%u bytes)\n", name, (unsigned)n);
        else if ((st = prs_decompress(packed, packed_size, out, n, &n)) != PRS_OK) {
            free(out);
            out = NULL;
        }
    }
    if (st != PRS_OK)
        plat_log("%s: bad PRS data (%d)\n", name, (int)st);
    free(packed);
    if (out)
        *size = n;
    return out;
}
