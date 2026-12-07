/* Driver logic check for port/common/snd.c (run by tests/test_snd.py), on a made-up
 * sound file: two parts on a playlist, a plain voice and a two-layer FM voice, and
 * a sound effect in sequence bank 1 started and stopped over the music.
 * Checks what the 68000 driver would have done with it: the order of the parts,
 * when notes key on and off, which slots they get, and the level, pan and FM
 * registers it computes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/snd.c"

static uint8_t snd[0x4000];

static void w16(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void w32(uint8_t *p, unsigned long v) { w16(p, (unsigned)(v >> 16)); w16(p + 2, (unsigned)v & 0xFFFF); }

#define BANK 0x100          /* in the file; sound RAM 0xA100 */
#define WAVE 0x400          /* from the bank */
#define EFFECTS 0x3000      /* sequence bank 1, in the file */

/* A layer: 16-bit looped sample, instant attack, no decay, release rate 31. */
static void layer(uint8_t *l, unsigned flags, unsigned tl, unsigned mod, unsigned send, unsigned from)
{
    memset(l, 0, 32);
    l[1] = 127;
    l[2] = (uint8_t)flags;
    l[3] = 0x20;
    w16(l + 4, WAVE);
    w16(l + 6, 0);
    w16(l + 8, 64);
    w16(l + 10, 0x001F);
    w16(l + 12, 0x001F);
    l[15] = (uint8_t)tl;
    w16(l + 16, mod);
    l[24] = (uint8_t)send;
    l[25] = 60;
    l[27] = l[28] = (uint8_t)from;
}

static void make_snd(void)
{
    uint8_t *b = snd + BANK;
    w32(snd, SND_RAM_SND + BANK);
    w32(snd + 4, 0x80000000ul | 0x1000);
    w32(snd + 8, (unsigned long)(0x11u << 24) | (SND_RAM_SND + EFFECTS));
    w32(snd + 12, 0x80000000ul | 0x100);
    w16(snd + 16, 0xFFFF);
    w16(b, 12);             /* mixer table: two voices before it */
    w16(b + 2, 30);         /* velocity table */
    w16(b + 4, 40);
    w16(b + 6, 50);
    w16(b + 8, 0x60);
    w16(b + 10, 0x90);
    b[12] = 0xE0;           /* mixer: the DSP's first output, full level */
    /* velocity table: from velocity 1 up, level = 32 + velocity */
    memcpy(b + 30, "\x00\x00\x20\x02\x7f\x7f\x00\x7f\x7f\x00", 10);
    b[0x60] = 2;            /* voice 0: bend range 2, one layer, panned 3 steps to the right */
    layer(b + 0x64, 0, 16, 0, 0xE3, 0);
    b[0x90] = 2;            /* voice 1: layer 0 feeds back into itself and modulates layer 1 */
    b[0x92] = 1;
    layer(b + 0x94, 0, 10, 0x8000, 0x00, 0);
    layer(b + 0xB4, 0x20, 0, 0x7000, 0xE0, 0);
    for (int i = 0; i <= 64; i++)
        w16(b + WAVE + i * 2, (unsigned)((i < 32 ? i : 64 - i) * 1000 - 16000) & 0xFFFF);
}

/* A sequence bank with one song at 120 beats a minute, 480 ticks a beat. */
static size_t make_seq(uint8_t *q, const uint8_t *track, size_t n)
{
    w16(q, 1);
    w32(q + 2, 6);
    w16(q + 6, 480);
    w16(q + 8, 1);
    w16(q + 10, 16);
    w16(q + 12, 0);
    w32(q + 14, 0);
    w32(q + 18, 500000);
    memcpy(q + 22, track, n);
    return 22 + n;
}

struct key { unsigned long at; unsigned slot, ch, key; bool on; uint16_t reg[12], slot0_send; };
static struct key keys[64];
static unsigned nkeys;
static unsigned long now;

static void on_key(const struct snd_song *s, unsigned n, bool on)
{
    if (nkeys < 64) {
        struct key *k = &keys[nkeys++];
        k->at = now;
        k->slot = n;
        k->ch = s->slot[n].ch;
        k->key = s->slot[n].key;
        k->on = on;
        memcpy(k->reg, s->slot[n].reg, sizeof k->reg);
        k->slot0_send = s->slot[0].reg[11];
    }
}

static int failed;
static void check(const char *what, long got, long want);

/* Sequence bank 1: one song, tone bank 0's voice 0 on channel 0, key 72 held for
 * 200 ticks. Started over the music on control number 1, it takes the slot at the
 * head of the free ones; starting it again lets the first note go; a stop keys
 * its note off at once. */
static void check_effects(const struct snd_banks *banks, const struct snd_part *parts, const uint8_t *playlist)
{
    static const uint8_t track[] = { 0xB0, 32, 0, 0, 0xC0, 0, 0, 0x00, 72, 100, 200, 0, 0x83 };
    static struct snd_song s;
    make_seq(snd + EFFECTS, track, sizeof track);
    snd_trace = NULL;
    snd_song_start(&s, banks, parts, 2, playlist);
    short out[2];
    while (s.sample < SND_RATE)
        snd_render(&s, out, 1);
    unsigned head = s.queue[s.q_head], free_before = s.q_free;
    check("no such number", snd_effect_start(&s, 0, 1, 0) || snd_effect_start(&s, 8, 1, 0), false);
    check("no such bank", snd_effect_start(&s, 1, 2, 0), false);
    check("no such song", snd_effect_start(&s, 1, 1, 1), false);
    check("effect starts", snd_effect_start(&s, 1, 1, 0), true);
    check("nothing before the next step", s.slot[head].kyonb, false);
    while (s.timer_seq != SND_TIMER_SEQ)
        snd_render(&s, out, 1);
    check("effect keyed on at the next step", s.slot[head].kyonb && s.slot[head].seq == 1, true);
    check("on the free slot at the head", s.slot[head].key, 72);
    check("one slot more held", (long)free_before - s.q_free, 1);
    snd_effect_start(&s, 1, 1, 0);
    check("restarting lets it go", s.slot[head].held, false);
    do
        snd_render(&s, out, 1);
    while (s.timer_seq != SND_TIMER_SEQ);
    unsigned again = 32;
    for (unsigned n = 0; n < SND_SLOTS; n++)
        if (s.slot[n].held && s.slot[n].seq == 1)
            again = n;
    check("restarted note", again < 32 && s.slot[again].kyonb, true);
    snd_effect_stop(&s, 1);
    check("stop keys it off", again < 32 && !s.slot[again].kyonb && !s.slot[again].held, true);
    check("and frees its number", s.seq[1].on, false);
}

static void check(const char *what, long got, long want)
{
    if (got != want) {
        printf("FAIL %s: got %ld (0x%lx), want %ld (0x%lx)\n", what, got, (unsigned long)got, want, (unsigned long)want);
        failed++;
    }
}

int main(void)
{
    /* Part 0: its set-up, then between the loop marks two notes on channel 0 and
     * a chord on the FM voice. Part 1: one note; its set-up is never played. */
    static const uint8_t track0[] = {
        0xB0, 32, 0, 0,  0xC0, 0, 0,  0xB0, 7, 100, 0,
        0xB1, 32, 0, 0,  0xC1, 1, 0,
        0x82, 0,
        0x00, 60, 40, 96, 120,          /* 120 ticks on: key 60, velocity 40, gate 96 */
        0xB0, 10, 127, 60,              /* 60 ticks on: pan hard right */
        0x00, 62, 40, 200, 60,          /* still held when it is struck again */
        0x00, 62, 40, 96, 120,
        0x01, 72, 100, 96, 120,         /* FM voice, key 72 */
        0x82, 0, 0x83,
    };
    static const uint8_t track1[] = {
        0xC0, 1, 0,
        0x82, 0,
        0x00, 64, 127, 96, 240,
        0xB0, 10, 0, 100,               /* pan hard left, as the last event before the loop mark */
        0x82, 140, 0x83,
    };
    static uint8_t seq0[256], seq1[256];
    struct snd_part parts[2] = { { seq0, 0 }, { seq1, 0 } };
    static const uint8_t playlist[] = { 0, 1, 0x80, 0, 0xFF };
    static struct snd_banks banks;
    static struct snd_song s;

    make_snd();
    parts[0].size = make_seq(seq0, track0, sizeof track0);
    parts[1].size = make_seq(seq1, track1, sizeof track1);
    snd_driver(NULL, 0);
    snd_trace = on_key;
    check("area map", snd_banks_parse(&banks, snd, sizeof snd), true);
    check("song starts", snd_song_start(&s, &banks, parts, 2, playlist), true);
    check("ticks per timer period, 24.8", (long)s.seq[0].rate, 512000 / (500000 / 480));

    int peak = 0;
    for (now = 0; now < 3 * SND_RATE; now++) {
        short out[2];
        snd_render(&s, out, 1);
        if (abs(out[1]) > peak)
            peak = abs(out[1]);
    }
    check("something is heard", peak > 1000, true);

    /* key ons, in order: (key, slot). Slots come 0, 8, 16, 24, 1, ...; the note
     * struck while held keeps its slot. Part 1 follows part 0, then part 0 again. */
    static const int want[][2] = {
        { 60, 0 }, { 62, 8 }, { 62, 8 }, { 72, 16 }, { 72, 24 }, { 64, 1 }, { 60, 9 }, { 62, 17 },
    };
    unsigned found = 0;
    const struct key *on[8] = { 0 }, *first_off = NULL, *restruck_off = NULL;
    for (unsigned i = 0; i < nkeys; i++) {
        if (!keys[i].on) {
            if (!first_off && keys[i].slot == 0)
                first_off = &keys[i];
            if (found == 2 && !restruck_off && keys[i].slot == 8)
                restruck_off = &keys[i];
            continue;
        }
        if (found < 8) {
            char what[32];
            sprintf(what, "key of note %u", found);
            check(what, keys[i].key, want[found][0]);
            sprintf(what, "slot of note %u", found);
            check(what, keys[i].slot, want[found][1]);
            on[found] = &keys[i];
        }
        found++;
    }
    check("notes in three seconds", found >= 8, true);
    if (found < 8 || !first_off || !restruck_off)
        return 1;

    /* Timing: the sequencer runs every 88 samples and counts 491/256 ticks each
     * time, so 120 ticks are up on its 63rd run. The gate of 96 runs from the
     * note's own time, 213/256 of a tick before that run: 50 runs. */
    check("first key on", (long)on[0]->at, 63 * 88 - 1);
    check("second key on", (long)(on[1]->at - on[0]->at), 63 * 88);
    check("first key off", (long)(first_off->at - on[0]->at), 50 * 88);
    check("restrike releases the slot first", (long)restruck_off->at, (long)on[2]->at);

    /* Level: velocity 40 -> 32 + 40 + 1 = 73 by the table, less the layer's TL of
     * 16 -> 69; volume 100 -> 101 of 128; 69 * 101 / 64 = 108 of 255 -> TL 147. */
    check("TL from velocity, layer and volume", on[0]->reg[6] & 0xFF, 255 - ((69 * 101 - 1) >> 6));
    /* Pan: the layer's until controller 10 sets one; 127 is 15 steps off the left. */
    check("layer pan", on[0]->reg[11] >> 8, 0xE3);
    check("controller pan", on[1]->reg[11] >> 8, 0xEF);
    /* the note still ringing on slot 0 was panned too, as channel 0's are */
    check("pan of a sounding note", on[1]->slot0_send >> 8, 0xEF);
    /* Pitch: the unity key plays at OCT 0, FNS 0; an octave up at OCT 1. */
    check("pitch at the unity key", on[0]->reg[8], 0);
    check("pitch an octave up", on[3]->reg[8], 1 << 11);
    /* FM: the modulator (slot 16) reads its own stack entry; the carrier (slot 24)
     * reads the modulator's, 8 slots back, as offset 24. Its level ignores the
     * velocity; the carrier's doesn't. */
    check("modulator FM register", on[3]->reg[7], 0x8000);
    check("carrier FM register", on[4]->reg[7], 0x7000 | 24 << 6 | 24);
    check("modulator level", on[3]->reg[6] & 0xFF, 10);
    check("carrier level", on[4]->reg[6] & 0xFF, 255 - ((128 * 128 - 1) >> 6));
    /* The loop mark forgets controller pans, and part 1's set-up (program 1) was skipped. */
    check("part 1 plays voice 0", on[5]->reg[11] >> 8, 0xE3);
    /* But not the pan of the event just before the mark: the driver reads the mark
     * with that event, and acts on the event afterwards. */
    check("pan set just before a loop mark", on[6]->reg[11] >> 8, 0xFF);
    /* 100 + 140 + 120 ticks from part 1's note to part 0's first: the mark's delta counts */
    check("time across the loop mark", (long)(on[6]->at - on[5]->at), 188 * 88);
    check("part 1 at full velocity", on[5]->reg[6] & 0xFF, 255 - ((((128 * 240 - 1) >> 8) + 1) * 101 - 1) / 64);

    check_effects(&banks, parts, playlist);
    printf("%u key ons and a sound effect checked, %d failures\n", found < 8 ? found : 8, failed);
    return failed != 0;
}
