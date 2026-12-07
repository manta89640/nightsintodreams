#!/usr/bin/env python3
"""Checks port/common/recip.h's recip40 against the true quotient floor(2^40 / d)
for every d it is used for (2^20 < d < 2^31): the terrain projection's divide,
done without the divide unit. Exhaustive, so a pass proves it exact."""
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

HARNESS = r"""
#include <stdio.h>
#include "recip.h"

int main(void)
{
    unsigned long long bad = 0, n = 0;
    for (uint32_t d = 0x00100001u;; d++) {
        uint32_t want = (uint32_t)((UINT64_C(1) << 40) / d);
        if (recip40(d) != want && bad++ < 5)
            printf("d=%08X: %u, want %u\n", d, recip40(d), want);
        n++;
        if (d == 0x7FFFFFFFu)
            break;
    }
    printf("%llu %llu\n", n, bad);
    return bad != 0;
}
"""


def main():
    with tempfile.TemporaryDirectory() as tmp:
        src, exe = os.path.join(tmp, "recip.c"), os.path.join(tmp, "recip")
        with open(src, "w") as f:
            f.write(HARNESS)
        subprocess.run(["cc", "-std=c99", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-I" + os.path.join(ROOT, "port", "common"), src, "-o", exe], check=True)
        r = subprocess.run([exe], capture_output=True, text=True)
    n, bad = (int(x) for x in r.stdout.split()[-2:])
    if r.returncode or bad:
        print(r.stdout)
        print("test_recip: FAIL (%d of %d differ)" % (bad, n))
        return 1
    print("test_recip: OK (recip40 exact for all %d divisors)" % n)
    return 0


if __name__ == "__main__":
    sys.exit(main())
