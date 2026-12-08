/* Records a stage's costliest sound effects for the DSi port: each played alone
 * by the exact player (port/common/snd.c), as the Saturn plays it, and
 * resampled to the DS mixer's rate. port/dsi/music.c mixes a recording into
 * the music in place of rendering the effect's FM, which the DSi can't afford
 * at the SCSP's rate (docs/sound.md, "Recorded effects").
 *
 *   fx_prerender FILES STEM OUT [--all] [--list]
 *
 * FILES is the user's extracted game files (extracted/<region>/files), STEM one
 * of FORE ALPS MAG SEA RUBB SNOW, OUT the file to write: the ROM's data, built
 * from the user's own game files and never committed. --list prints every
 * effect with FM and what it costs; --all records every effect with FM.
 *
 * An effect is recorded if at its busiest it keeps COST_MIN or more slots
 * rendered at the SCSP's rate (FM, and what FM listens to), as the DSi's
 * renderer plays it, and if it ends by itself within MAX_SECONDS.
 *
 * OUT, little-endian:
 *   +0   "NFX1", u32 count, u32 rate (frames a second), u32 0
 *   +16  count entries of 12 bytes: u8 bank, u8 song, u16 0, u32 frames,
 *        u32 offset of its frames from the start of the file
 *   then the frames: 16-bit stereo, left then right
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/be.h"
#include "common/snd.h"
#include "common/snd_fast.h"
#include "common/snd_hw.h"
#include "common/snd_internal.h"
#include "common/snd_stage.h"
#include "platform/platform.h"

#define RATE        (16756991 / 512)    /* the DS mixer's: port/dsi/music.h MUSIC_RATE */
#define COST_MIN    2.0                 /* slots at the SCSP's rate, at the busiest WINDOW */
#define WINDOW      0.25                /* seconds */
#define MAX_SECONDS 10                  /* longer, or never ending: played live */
#define QUIET       4                   /* the tail below this (of 32767) is cut... */
#define FADE        (RATE / 100)        /* ...and the last 10 ms before it faded out */
#define TAPS        32                  /* the resampler's, each side */
#define CUTOFF      15000.0             /* Hz, under the DS mixer's 16364 */
#define CTL         1                   /* the sequence control number it plays on */

/* ---- the platform, for asset.c and snd_stage.c ---------------------------- */

static const char *root;

long plat_file_size(const char *name)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, name);
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fclose(f);
    return n;
}

long plat_file_read(const char *name, void *dst, size_t max)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, name);
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    long got = (long)fread(dst, 1, max, f);
    fclose(f);
    return got;
}

void plat_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

/* ---- what an effect costs the DSi ------------------------------------------ */

static struct snd_stage stage;
static struct snd_fast fast;
static struct snd_hw hw;
static const uint8_t channels[] = { 0, 1, 2, 3, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

/* The slots the DSi's renderer (FM at half rate, the effect at half the output
 * rate, ordinary voices on 14 channels) works out at the SCSP's rate for the
 * effect played alone, at its busiest WINDOW. */
static double cost(unsigned bank, unsigned song)
{
    static int16_t frame[2];
    enum { BLOCKS = (unsigned)(WINDOW * SND_RATE / SND_TIMER_SEQ), MOST = MAX_SECONDS * SND_RATE / SND_TIMER_SEQ };
    static unsigned load[MOST];
    if (!snd_stage_start_fast(&stage, &fast, RATE) ||
        !snd_hw_init(&hw, &stage.banks, stage.words, channels, sizeof channels))
        return 0;
    hw.sends = true;
    fast.hw = &hw;
    fast.fm_half = true;
    snd_fast_effect_half(&fast);
    fast.song.seq[0].on = false;
    snd_effect_start(&fast.song, CTL, bank, song);
    unsigned blocks = 0;
    for (uint32_t last = 0; blocks < MOST;) {
        snd_fast_render(&fast, frame, 1);
        for (struct snd_hw_event e; snd_hw_next(&hw, UINT32_MAX, &e);)
            ;
        if (fast.frame == last)
            continue;
        last = fast.frame;
        unsigned n = 0;
        for (unsigned k = 0; k < SND_SLOTS; k++)
            n += fast.careful >> k & 1;
        load[blocks++] = n;
        if (!fast.song.seq[CTL].on && !fast.careful)
            break;
    }
    snd_hw_free(&hw);
    double most = 0;
    unsigned sum = 0;
    for (unsigned b = 0; b < blocks; b++) {
        sum += load[b];
        if (b >= BLOCKS)
            sum -= load[b - BLOCKS];
        if ((double)sum / BLOCKS > most)
            most = (double)sum / BLOCKS;
    }
    return most;
}

/* ---- the recording ----------------------------------------------------------- */

static struct snd_song song;

/* The effect alone at the SCSP's rate, from the sequencer period it starts on
 * until the sequence has ended and what it left has died away; NULL if it
 * doesn't end within MAX_SECONDS. */
static int16_t *play(unsigned bank, unsigned which, unsigned *frames)
{
    enum { CHUNK = 441, MOST = MAX_SECONDS * SND_RATE };
    int16_t *out = malloc((size_t)MOST * 2 * sizeof *out);
    if (!out || !snd_stage_start(&stage, &song)) {
        free(out);
        return NULL;
    }
    song.seq[0].on = false;
    /* up to the sample before the driver's next step: the recording starts with it */
    int16_t skip[2 * SND_TIMER_SEQ];
    snd_render(&song, skip, song.timer_seq - 1);
    snd_effect_start(&song, CTL, bank, which);
    unsigned done = 0, loud = 0;
    while (done + CHUNK <= MOST) {
        snd_render(&song, out + done * 2, CHUNK);
        for (unsigned i = done * 2; i < (done + CHUNK) * 2; i++)
            if (abs(out[i]) >= QUIET)
                loud = i / 2 + 1;
        done += CHUNK;
        bool sounding = song.seq[CTL].on;
        for (unsigned k = 0; k < SND_SLOTS && !sounding; k++)
            sounding = song.slot[k].playing && song.slot[k].seq == CTL;
        if (!sounding && done - loud >= SND_RATE / 4)
            break;
    }
    if (done + CHUNK > MOST) {
        free(out);
        return NULL;
    }
    *frames = loud;
    return out;
}

static double sinc(double x)
{
    return fabs(x) < 1e-12 ? 1 : sin(M_PI * x) / (M_PI * x);
}

static double bessel0(double x)
{
    double sum = 1, term = 1;
    for (unsigned k = 1; k < 40; k++) {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
    }
    return sum;
}

/* From SND_RATE to RATE: a windowed sinc (Kaiser) low-pass at CUTOFF. */
static int16_t *resample(const int16_t *in, unsigned frames, unsigned *out_frames)
{
    const double ratio = (double)SND_RATE / RATE, fc = CUTOFF / SND_RATE, beta = 8.0;
    unsigned n = (unsigned)floor(frames / ratio);
    int16_t *out = malloc((size_t)(n ? n : 1) * 2 * sizeof *out);
    if (!out)
        return NULL;
    for (unsigned j = 0; j < n; j++) {
        double t = j * ratio, sum[2] = { 0, 0 };
        long first = (long)floor(t) - TAPS + 1;
        for (long k = first; k < first + 2 * TAPS; k++) {
            if (k < 0 || k >= (long)frames)
                continue;
            double d = t - (double)k, w = d / TAPS;
            if (fabs(w) >= 1)
                continue;
            double h = 2 * fc * sinc(2 * fc * d) * bessel0(beta * sqrt(1 - w * w)) / bessel0(beta);
            sum[0] += in[k * 2] * h;
            sum[1] += in[k * 2 + 1] * h;
        }
        for (unsigned c = 0; c < 2; c++) {
            double v = floor(sum[c] + 0.5);
            out[j * 2 + c] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
    }
    /* the last of the tail faded out, so that it ends on silence */
    for (unsigned j = n > FADE ? n - FADE : 0; j < n; j++)
        for (unsigned c = 0; c < 2; c++)
            out[j * 2 + c] = (int16_t)(out[j * 2 + c] * (int32_t)(n - j) / FADE);
    *out_frames = n;
    return out;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: fx_prerender FILES STEM OUT [--all] [--list]\n");
        return 2;
    }
    root = argv[1];
    const char *stem = argv[2], *path = argv[3];
    bool all = false, list = false;
    for (int i = 4; i < argc; i++) {
        all |= !strcmp(argv[i], "--all");
        list |= !strcmp(argv[i], "--list");
    }
    if (!snd_stage_load(&stage, stem, 0)) {
        fprintf(stderr, "fx_prerender: can't load %s's sound files\n", stem);
        return 1;
    }

    enum { MOST = 256 };
    static struct {
        uint8_t bank, song;
        unsigned frames;
        int16_t *pcm;
    } take[MOST];
    unsigned count = 0, live = 0;
    double seconds = 0;
    for (unsigned bank = 1; bank <= 3; bank++) {
        const struct snd_banks *b = &stage.banks;
        if (!b->seq[bank] || b->seq_size[bank] < 2)
            continue;
        unsigned songs = be16(stage.snd + (b->seq[bank] - SND_RAM_SND));
        for (unsigned which = 0; which < songs && count < MOST; which++) {
            double slots = cost(bank, which);
            if (slots == 0)
                continue;               /* no FM */
            bool wanted = all || slots >= COST_MIN;
            unsigned frames = 0, n = 0;
            int16_t *exact = wanted || list ? play(bank, which, &frames) : NULL;
            if (list)
                printf("%s %u %2u: %.2f slots at the SCSP's rate, %s\n", stem, bank, which, slots,
                       exact ? "ends" : "doesn't end");
            if (!wanted || !exact) {
                live += wanted;
                free(exact);
                continue;
            }
            int16_t *pcm = resample(exact, frames, &n);
            free(exact);
            if (!pcm)
                return 1;
            take[count].bank = (uint8_t)bank;
            take[count].song = (uint8_t)which;
            take[count].frames = n;
            take[count].pcm = pcm;
            count++;
            seconds += (double)n / RATE;
        }
    }

    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "fx_prerender: can't write %s\n", path);
        return 1;
    }
    uint8_t head[16] = { 'N', 'F', 'X', '1' };
    put32(head + 4, count);
    put32(head + 8, RATE);
    fwrite(head, 1, sizeof head, f);
    uint32_t at = 16 + 12 * count;
    for (unsigned i = 0; i < count; i++) {
        uint8_t e[12] = { take[i].bank, take[i].song };
        put32(e + 4, take[i].frames);
        put32(e + 8, at);
        fwrite(e, 1, sizeof e, f);
        at += take[i].frames * 4;
    }
    for (unsigned i = 0; i < count; i++) {
        for (unsigned j = 0; j < take[i].frames * 2; j++) {
            uint8_t v[2] = { (uint8_t)take[i].pcm[j], (uint8_t)((uint16_t)take[i].pcm[j] >> 8) };
            fwrite(v, 1, 2, f);
        }
        free(take[i].pcm);
    }
    if (fclose(f)) {
        fprintf(stderr, "fx_prerender: can't write %s\n", path);
        return 1;
    }
    printf("fx_prerender: %s: %u effects recorded, %.1f s, %u KB%s\n", stem, count, seconds, at >> 10,
           live ? " (some too long, played live)" : "");
    snd_stage_free(&stage);
    return 0;
}
