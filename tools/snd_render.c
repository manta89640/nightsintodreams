/* Host harness for port/common/snd.c: renders one song to a WAV file.
 *   snd_render <x.SND bin> <x.SEQ bin> <seq bank offset> <song> <seconds> <out.wav> <SDDRVS.TSK>
 * Built and driven by tools/snd_render.py. */
#include <stdio.h>
#include <stdlib.h>

#include "common/snd.h"

static unsigned char *slurp(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *buf = malloc(*size);
    if (buf && fread(buf, 1, *size, f) != *size) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    return buf;
}

static void put32(FILE *f, unsigned v) { fputc(v, f); fputc(v >> 8, f); fputc(v >> 16, f); fputc(v >> 24, f); }
static void put16(FILE *f, unsigned v) { fputc(v, f); fputc(v >> 8, f); }

int main(int argc, char **argv)
{
    if (argc != 8 && argc != 9) {
        fprintf(stderr, "usage: snd_render SND SEQ offset song seconds out.wav SDDRVS.TSK\n");
        return 2;
    }
    size_t snd_size, seq_size;
    unsigned char *snd = slurp(argv[1], &snd_size), *seq = slurp(argv[2], &seq_size);
    unsigned long off = strtoul(argv[3], NULL, 0);
    unsigned song = (unsigned)atoi(argv[4]);
    unsigned frames = (unsigned)(atof(argv[5]) * SND_RATE);
    if (!snd || !seq || off >= seq_size) {
        fprintf(stderr, "snd_render: cannot read input\n");
        return 1;
    }
    size_t drv_size;
    unsigned char *drv = slurp(argv[7], &drv_size);
    if (drv)
        snd_driver(drv, drv_size);
    static struct snd_banks banks;
    static struct snd_song s;
    snd_banks_parse(&banks, snd, snd_size);
    if (!snd_song_start(&s, &banks, seq + off, seq_size - off, song)) {
        fprintf(stderr, "snd_render: no song %u at 0x%lx\n", song, off);
        return 1;
    }
    if (argc == 9)                  /* channels to keep, as a bit mask */
        s.mute = (uint16_t)~strtoul(argv[8], NULL, 0);
    FILE *out = fopen(argv[6], "wb");
    if (!out)
        return 1;
    fputs("RIFF", out); put32(out, 36 + frames * 4); fputs("WAVEfmt ", out);
    put32(out, 16); put16(out, 1); put16(out, 2); put32(out, SND_RATE); put32(out, SND_RATE * 4);
    put16(out, 4); put16(out, 16); fputs("data", out); put32(out, frames * 4);
    static short buf[2 * 4096];
    int peak = 0;
    unsigned long clipped = 0, total = frames * 2ul;
    while (frames) {
        unsigned n = frames < 4096 ? frames : 4096;
        snd_render(&s, buf, n);
        for (unsigned i = 0; i < n * 2; i++) {
            put16(out, (unsigned short)buf[i]);
            int a = buf[i] < 0 ? -buf[i] : buf[i];
            if (a > peak)
                peak = a;
            clipped += a >= 32767;
        }
        frames -= n;
    }
    fclose(out);
    printf("%s: peak %d, clipped %.3f%%, voices up to %u, %u stolen, %s\n", argv[6], peak,
           100.0 * clipped / total, s.voices_peak, s.steals, s.ended ? "song ended" : "still playing");
    return 0;
}
