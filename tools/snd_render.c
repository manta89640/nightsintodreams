/* Host harness for port/common/snd.c: renders the music to a WAV file.
 *   snd_render SND SEQ SDDRVS.TSK out.wav seconds playlist offset... [--channel N] [--dry]
 *              [--fast RATE] [--trace FILE [--snap N]] [--passes FILE] [--cmd T:OP,CTL,BANK,SONG]...
 *              [--effects-only] [--music-only]
 * --fast: with the fast renderer (port/common/snd_fast.c) at RATE frames a second
 * instead of the exact player.
 * --passes: run the pitch pass at the sample times listed in FILE instead of on
 * the player's own timer (to follow the reference's, which loses periods).
 * playlist is what the game writes to sound RAM 0x7C0 (comma separated); each
 * offset is a sequence bank in SEQ, for part 0, 1, ... Built and driven by
 * tools/snd_render.py.
 * --cmd: a sound effect command at sample T (at the output rate), in time order,
 * as tools/snd_ref takes them: OP 1 starts sequence BANK:SONG on control number
 * CTL, OP 2 stops CTL. --effects-only, --music-only: leave the other out of the mix. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/snd.h"
#include "common/snd_fast.h"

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

static FILE *trace, *passes;
static unsigned long now, snap;

/* The same lines as tools/snd_ref writes, for tools/snd_compare.py. */
static void on_key(const struct snd_song *s, unsigned n, bool on)
{
    const struct snd_slot *t = &s->slot[n];
    if (!on) {
        fprintf(trace, "%lu off slot=%u env=%u\n", now, n, t->eg_level);
        return;
    }
    fprintf(trace, "%lu on slot=%u seq=%u ch=%u key=%u vel=%u layer=%05lx regs=", now, n, t->seq, t->ch, t->key, t->vel,
            (unsigned long)(t->layer - s->banks->snd) + SND_RAM_SND);
    for (unsigned r = 0; r < 12; r++)
        fprintf(trace, "%04x%s", t->reg[r], r < 11 ? "," : "\n");
}

int main(int argc, char **argv)
{
    if (argc < 8) {
        fprintf(stderr, "usage: snd_render SND SEQ SDDRVS.TSK out.wav seconds playlist offset... "
                        "[--channel N] [--dry] [--fast RATE] [--trace FILE [--snap N]] [--passes FILE]\n");
        return 2;
    }
    size_t snd_size, seq_size, drv_size;
    unsigned char *snd = slurp(argv[1], &snd_size), *seq = slurp(argv[2], &seq_size);
    unsigned char *drv = slurp(argv[3], &drv_size);
    unsigned rate = SND_RATE;
    if (!snd || !seq) {
        fprintf(stderr, "snd_render: cannot read input\n");
        return 1;
    }
    if (drv)
        snd_driver(drv, drv_size);

    uint8_t playlist[64];
    unsigned n = 0;
    for (const char *p = argv[6]; *p && n < sizeof playlist - 1;) {
        char *e;
        playlist[n++] = (uint8_t)strtoul(p, &e, 0);
        p = *e ? e + 1 : e;
    }
    playlist[n] = 0xFF;

    struct snd_part parts[SND_PARTS];
    unsigned nparts = 0;
    int solo = -1, i = 7;
    bool dry = false, fast = false;
    uint8_t mute_seq = 0;
    static struct { unsigned long at; unsigned op, ctl, bank, song; } cmd[1024];
    unsigned ncmd = 0, next_cmd = 0;
    for (; i < argc && argv[i][0] != '-'; i++) {
        unsigned long off = strtoul(argv[i], NULL, 0);
        if (nparts == SND_PARTS || off >= seq_size) {
            fprintf(stderr, "snd_render: bad part %s\n", argv[i]);
            return 1;
        }
        parts[nparts].seq = seq + off;
        parts[nparts++].size = seq_size - off;
    }
    for (; i < argc; i++) {
        if (!strcmp(argv[i], "--channel") && i + 1 < argc) {
            solo = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--dry")) {
            dry = true;
        } else if (!strcmp(argv[i], "--fast") && i + 1 < argc) {
            fast = true;
            rate = (unsigned)atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--cmd") && i + 1 < argc && ncmd < sizeof cmd / sizeof cmd[0]) {
            cmd[ncmd].bank = cmd[ncmd].song = 0;
            if (sscanf(argv[++i], "%lu:%u,%u,%u,%u", &cmd[ncmd].at, &cmd[ncmd].op, &cmd[ncmd].ctl, &cmd[ncmd].bank,
                       &cmd[ncmd].song) < 3) {
                fprintf(stderr, "snd_render: bad --cmd %s\n", argv[i]);
                return 2;
            }
            ncmd++;
        } else if (!strcmp(argv[i], "--effects-only")) {
            mute_seq = 1;
        } else if (!strcmp(argv[i], "--music-only")) {
            mute_seq = 0xFE;
        } else if (!strcmp(argv[i], "--passes") && i + 1 < argc) {
            passes = fopen(argv[++i], "r");
        } else if (!strcmp(argv[i], "--snap") && i + 1 < argc) {
            snap = strtoul(argv[++i], NULL, 0);
        } else if (!strcmp(argv[i], "--trace") && i + 1 < argc) {
            trace = fopen(argv[++i], "w");
            snd_trace = trace ? on_key : NULL;
        } else {
            fprintf(stderr, "snd_render: unknown option %s\n", argv[i]);
            return 2;
        }
    }

    static struct snd_banks banks;
    static struct snd_fast f;
    struct snd_song *s = &f.song;       /* the exact player uses just this of it */
    unsigned frames = (unsigned)(atof(argv[5]) * rate);
    snd_banks_parse(&banks, snd, snd_size);
    if (fast && (trace || passes)) {
        fprintf(stderr, "snd_render: --trace and --passes are the exact player's\n");
        return 2;
    }
    int16_t *words = malloc(snd_size);
    if (!words)
        return 1;
    snd_fast_words(snd, snd_size, words);
    if (fast ? !snd_fast_start(&f, &banks, parts, nparts, playlist, rate, words)
             : !snd_song_start(s, &banks, parts, nparts, playlist)) {
        fprintf(stderr, "snd_render: cannot start the song\n");
        return 1;
    }
    if (solo >= 0)
        s->mute = (uint16_t)~(1u << solo);
    s->no_effect = dry;
    s->mute_seq = mute_seq;

    FILE *out = fopen(argv[4], "wb");
    if (!out)
        return 1;
    fputs("RIFF", out); put32(out, 36 + frames * 4); fputs("WAVEfmt ", out);
    put32(out, 16); put16(out, 1); put16(out, 2); put32(out, rate); put32(out, rate * 4);
    put16(out, 4); put16(out, 16); fputs("data", out); put32(out, frames * 4);
    int peak = 0;
    unsigned long clipped = 0, total = frames * 2ul;
    long next_pass = -1;
    uint32_t sum = 0;                   /* of every sample; the DSi's boot check prints the same */
    for (; now < frames; now++) {
        short buf[2];
        if (passes) {
            while (next_pass < (long)now)
                if (fscanf(passes, "%ld", &next_pass) != 1)
                    next_pass = 0x7FFFFFFF;
            s->timer_pitch = next_pass == (long)now ? 1 : 0xFFFF;
        }
        if (trace && snap && now % snap == 0) {
            fprintf(trace, "%lu snap", now);
            for (unsigned n = 0; n < SND_SLOTS; n++) {
                fprintf(trace, " %u", s->slot[n].eg_phase);
                for (unsigned r = 0; r < 12; r++)
                    fprintf(trace, ",%04x", s->slot[n].reg[r]);
            }
            fprintf(trace, "\n");
        }
        for (; next_cmd < ncmd && cmd[next_cmd].at <= now; next_cmd++) {
            if (cmd[next_cmd].op == 1)
                snd_effect_start(s, cmd[next_cmd].ctl, cmd[next_cmd].bank, cmd[next_cmd].song);
            else if (cmd[next_cmd].op == 2)
                snd_effect_stop(s, cmd[next_cmd].ctl);
        }
        if (fast)
            snd_fast_render(&f, buf, 1);
        else
            snd_render(s, buf, 1);
        for (unsigned k = 0; k < 2; k++) {
            sum = sum * 31 + (unsigned short)buf[k];
            put16(out, (unsigned short)buf[k]);
            int a = buf[k] < 0 ? -buf[k] : buf[k];
            if (a > peak)
                peak = a;
            clipped += a >= 32767;
        }
    }
    fclose(out);
    if (trace)
        fclose(trace);
    printf("%s: peak %d, clipped %.3f%%, slots up to %u, %u taken while held, %s, sum %08lx\n", argv[4], peak,
           100.0 * clipped / total, s->slots_peak, (unsigned)s->steals, s->seq[0].ended ? "song ended" : "still playing",
           (unsigned long)sum);
    return 0;
}
