/* SCSP check for port/common/snd.c (run by tests/test_snd.py): replays the slot
 * register writes the real driver made on the reference (tools/snd_ref, --log)
 * into the player's slots, and compares its output with the reference's, sample
 * for sample. With "dsp", the stage's effect program runs too, as it does on the
 * reference unless that was run with --dry.
 *   replay ram.bin ref.log ref.wav [dsp [SDDRVS.TSK]]
 * ram.bin is the reference's sound RAM from 0xA000 (--ram): the *SND file with the
 * sequences in place. A slot being set up for its next note can run off the end
 * of its old sample into them, or for a sample or two read from the driver's own
 * memory below it, which SDDRVS.TSK fills in. Not its work areas, which change as
 * it runs: what follows such a read (five seconds, for the effect's echoes of it)
 * is counted apart and doesn't fail. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/snd.c"

/* Whether a slot reads the driver's work memory, which the player can't know. */
static bool reads_work_ram(const struct snd_song *s)
{
    for (unsigned n = 0; n < SND_SLOTS; n++) {
        const struct snd_slot *t = &s->slot[n];
        uint32_t at = t->pcm8 ? t->sa + t->addr : (t->sa & ~1u) + t->addr * 2u;
        if (t->playing && !t->noise && !t->silent && at + 8 >= driver_size && at < SND_RAM_SND)
            return true;
    }
    return false;
}

static unsigned char *slurp(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *buf = malloc(*size + 1);
    if (buf && fread(buf, 1, *size, f) != *size) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    if (buf)
        buf[*size] = 0;
    return buf;
}

int main(int argc, char **argv)
{
    size_t snd_size, log_size, wav_size;
    if (argc < 4 || argc > 6) {
        fprintf(stderr, "usage: replay ram.bin log wav [dsp [SDDRVS.TSK]]\n");
        return 2;
    }
    unsigned char *snd = slurp(argv[1], &snd_size), *log = slurp(argv[2], &log_size), *wav = slurp(argv[3], &wav_size);
    if (!snd || !log || !wav || wav_size < 44) {
        fprintf(stderr, "replay: cannot read input\n");
        return 2;
    }
    static struct snd_banks banks;
    static struct snd_song s;
    size_t tsk_size;
    unsigned char *tsk = argc == 6 ? slurp(argv[5], &tsk_size) : NULL;
    if (tsk)
        snd_driver(tsk, tsk_size);
    snd_banks_parse(&banks, snd, snd_size);
    s.banks = &banks;

    const short *ref = (const short *)(wav + 44);
    long frames = (long)((wav_size - 44) / 4), t = 0, bad = 0, first_bad = -1, unknown = 0, after = 0, until = -1;
    int worst = 0;
    char *line = (char *)log;
    while (line && *line) {
        char *next = strchr(line, '\n');
        long at;
        unsigned a, b, c, d, e;
        int used = 0;
        if (next)
            *next++ = 0;
        if (sscanf(line, "%ld state sc=%u lfsr=%u mdec=%u", &at, &a, &b, &c) == 4) {
            s.sample = a;
            s.lfsr = b;
            if (argc >= 5) {
                dsp_load(&s);
                s.dsp.mdec = c;
            }
        } else if (sscanf(line, "%ld slot %u lfo=%u,%u eg=%u,%u regs=%n", &at, &a, &b, &c, &d, &e, &used) == 6 && used) {
            struct snd_slot *v = &s.slot[a & 31];
            const char *p = line + used;
            v->lfo_count = (uint8_t)b;
            v->lfo_time = (uint16_t)c;
            v->eg_phase = (uint8_t)d;
            v->eg_level = (uint16_t)e;
            for (unsigned r = 0; r < 12; r++, p += 5)
                slot_write(&s, a & 31, r, (unsigned)strtoul(p, NULL, 16));
        } else if (sscanf(line, "%ld w %u %u %x", &at, &a, &b, &c) == 4 || sscanf(line, "%ld coef %u %x", &at, &a, &c) == 3) {
            /* writes logged at sample `at` were made before the reference produced it */
            for (; t < at && t < frames; t++) {
                short out[2];
                if (reads_work_ram(&s)) {
                    unknown++;
                    until = t + SND_RATE * 5;
                }
                sample(&s, out);
                for (int k = 0; k < 2; k++) {
                    int diff = abs(out[k] - ref[t * 2 + k]);
                    if (diff && t <= until) {
                        after++;
                        continue;
                    }
                    if (diff > worst)
                        worst = diff;
                    if (diff && first_bad < 0)
                        first_bad = t;
                    bad += diff != 0;
                }
            }
            if (strstr(line, " coef "))
                s.dsp.coef[a & 63] = (int16_t)((int16_t)c >> 3);
            else
                slot_write(&s, a & 31, b, c);
        }
        line = next;
    }
    printf("%ld samples replayed; %ld differ, worst by %d", t, bad, worst);
    if (unknown)
        printf("; %ld read the driver's work memory, %ld differ after them", unknown, after);
    if (first_bad >= 0)
        printf(" (first at %ld)", first_bad);
    printf("\n");
    return bad != 0;
}
