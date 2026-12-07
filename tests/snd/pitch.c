/* Pitch check for port/common/snd.c (run by tests/test_snd.py): the pitch register
 * the player computes for every key, with and without the driver's tables, against
 * 2^((key - unity + fine/256) / 12), over the range the driver's octave table covers. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "common/snd.c"

int main(int argc, char **argv)
{
    static unsigned char tsk[65536];
    size_t n = 0;
    FILE *f = argc > 1 ? fopen(argv[1], "rb") : NULL;
    if (f) {
        n = fread(tsk, 1, sizeof tsk, f);
        fclose(f);
    }
    double worst[2] = { 0, 0 };
    int cases = 0;
    for (int pass = 0; pass < 2; pass++) {
        snd_driver(pass && n ? tsk : NULL, pass ? n : 0);
        if (pass && !n)
            break;
        for (int unity = 0; unity < 128; unity++)
            for (int key = 0; key < 128; key++)
                for (int fine = -128; fine < 128; fine += 17) {
                    int semis = key - unity;
                    if (semis < -95 || semis > 94)      /* outside the driver's table */
                        continue;
                    double want = semis * 100 + fine * 100.0 / 256;
                    unsigned reg = pitch_reg((unsigned)key, (unsigned)unity, fine);
                    int oct = (int)(reg >> 11 & 15) - (reg & 0x4000 ? 16 : 0);
                    double got = 1200 * (oct + log2((1024 + (reg & 0x7FF)) / 1024.0));
                    double err = fabs(got - want);
                    if (err > worst[pass])
                        worst[pass] = err;
                    cases++;
                }
    }
    printf("%d cases; worst error %.2f cents (formula), %.2f cents (driver tables)\n",
           cases, worst[0], worst[1]);
    return worst[0] > 2.0 || worst[1] > 2.0;   /* FNS has 1024 steps to the octave */
}
