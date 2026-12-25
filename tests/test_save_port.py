#!/usr/bin/env python3
"""The port's save (port/common/save.c): what is written comes back, a damaged one is refused."""
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
COMMON = os.path.join(ROOT, "port", "common")

HARNESS = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "save.h"

static void fill(void *p, size_t n) { uint8_t *b = p; while (n--) *b++ = (uint8_t)rand(); }

#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main(void)
{
    static uint8_t a[SAVE_BYTES], b[SAVE_BYTES];
    static struct select_record r, r2, untouched;
    static struct score_table t, t2;
    for (int round = 0; round < 200; round++) {
        fill(&r, sizeof r);
        fill(&t, sizeof t);
        r.name[8] = 0;
        r.place = (int8_t)(round % SELECT_PLACES);
        save_pack(a, &r, &t);
        CHECK(save_unpack(a, sizeof a, &r2, &t2));
        CHECK(!memcmp(r.name, r2.name, 9) && r.place == r2.place && !memcmp(r.best, r2.best, sizeof r.best));
        for (int d = 0; d < SCORE_DREAMS; d++)
            for (int i = 0; i < SCORE_PLACES; i++) {
                const struct score_entry *x = &t.best[d][i], *y = &t2.best[d][i];
                CHECK(x->who == y->who && x->boss == y->boss && x->times == y->times && x->link == y->link);
                CHECK(x->total == y->total && !memcmp(x->mare, y->mare, sizeof x->mare));
            }
        save_pack(b, &r2, &t2);
        CHECK(!memcmp(a, b, sizeof a));
    }
    memset(&r2, 0x55, sizeof r2);
    untouched = r2;
    for (unsigned i = 0; i < SAVE_BYTES * 8; i++) {      /* any one bit wrong */
        a[i / 8] ^= (uint8_t)(1 << i % 8);
        CHECK(!save_unpack(a, sizeof a, &r2, &t2));
        a[i / 8] ^= (uint8_t)(1 << i % 8);
    }
    for (size_t n = 0; n < sizeof a; n++)                /* cut short */
        CHECK(!save_unpack(a, n, &r2, &t2));
    CHECK(!memcmp(&r2, &untouched, sizeof r2));
    memset(b, 0, sizeof b);
    CHECK(!save_unpack(b, sizeof b, &r2, &t2));
    r.place = SELECT_PLACES;
    save_pack(a, &r, &t);
    CHECK(!save_unpack(a, sizeof a, &r2, &t2));
    printf("PASS save: %u bytes, 200 round trips, every wrong bit and every cut refused\n", (unsigned)sizeof a);
    return 0;
}
"""


def main():
    with tempfile.TemporaryDirectory() as tmp:
        src, exe = os.path.join(tmp, "h.c"), os.path.join(tmp, "h")
        with open(src, "w") as f:
            f.write(HARNESS)
        subprocess.run(["cc", "-std=c99", "-O1", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                        f"-I{COMMON}", f"-I{ROOT}/port", src, os.path.join(COMMON, "save.c"), "-o", exe], check=True)
        return subprocess.run([exe]).returncode


if __name__ == "__main__":
    sys.exit(main())
