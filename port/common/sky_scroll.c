/* asm/game/0602C71C.s (func_0602C8D8), and the sky object of each PRG*P overlay. */
#include "sky_scroll.h"

#include <stdint.h>

#include "be.h"
#include "mtx.h"

/* math_sqrt32: square root, rounded down, always 16 steps. */
static uint32_t sqrt32(uint32_t v)
{
    uint32_t root = 0, rem = 0;
    for (int i = 0; i < 16; i++) {
        rem = (rem << 2) | (v >> 30);
        v <<= 2;
        root = root * 2 + 1;
        if (root > rem) {
            root -= 1;
        } else {
            rem -= root;
            root += 1;
        }
    }
    return root >> 1;
}

/* The middle 32 bits of a 64-bit product: 16.16 times 16.16. */
static int32_t mul16(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * b) >> 16);
}

/* The SH-2's 64/32 divider: rounds toward zero, saturates on overflow. */
static int32_t div64(int64_t num, int32_t den)
{
    if (den == 0)
        return num >= 0 ? INT32_MAX : INT32_MIN;
    int64_t q = num / den;
    return q > INT32_MAX ? INT32_MAX : q < INT32_MIN ? INT32_MIN : (int32_t)q;
}

/* math_normalize2d's quotient: v over the length, 16.16, with the
 * divider fed v's halves swapped (its low 16 bits come along). */
static int32_t over_len(int32_t v, int32_t len)
{
    uint32_t u = (uint32_t)v;
    int64_t num = (int64_t)(int16_t)(u >> 16) * 0x100000000LL + (uint32_t)(u << 16 | u >> 16);
    return div64(num, len);
}

void sky_scroll_update(struct sky_scroll *s, const struct cam_state *cam, unsigned stage,
                       bool odd, int32_t player_x, uint32_t tick_count)
{
    if (stage == 2 && !odd)
        return;
    int32_t dx = cam->x - s->last_x;
    int32_t dz = -(cam->z - s->last_z);
    /* the move's length (math_normalize2d) times its direction across the view */
    uint32_t sq = (uint32_t)mul16(dx, dx) + (uint32_t)mul16(dz, dz);
    int32_t len = (int32_t)(sqrt32(sq) << 8);
    int32_t across = mul16(over_len(dx, len), (int32_t)cam->cos_yaw << 2) +
                     mul16(over_len(dz, len), (int32_t)cam->sin_yaw << 2);
    s->travel_x += mul16(len, across);
    s->travel_y += cam->y - s->last_y;
    s->yaw_x = div64((int64_t)cam->gbr_yaw * 0x100000000LL, 0x00200000);
    s->pitch_y = div64((int64_t)cam->pitch * 0x100000000LL, 0x0023B1EA);
    s->last_x = cam->x;
    s->last_y = cam->y;
    s->last_z = cam->z;
    s->last_pitch = cam->pitch;
    s->last_yaw = cam->gbr_yaw;

    /* The overlays: the travel scaled by 1/8 (Magnet 3/16), plus a height. */
    static const int32_t height[6] = { 0x05200000, 0x00C00000, 0x00A00000, 0x00800000, 0, 0 };
    unsigned i = (stage >> 1) % 6;
    int32_t tx = s->travel_x >> 3, ty = s->travel_y >> 3;
    if (stage == 10) {
        tx = (s->travel_x >> 2) - (s->travel_x >> 2 >> 2);
        ty = (s->travel_y >> 2) - (s->travel_y >> 2 >> 2);
    }
    if (stage == 4 && player_x < 0x0D000000)
        return;     /* Forest: the sky stays put under the trees */
    s->nbg0_x = s->yaw_x + tx;
    s->nbg0_y = s->pitch_y + ty + height[i];

    if (stage == 0) {
        /* PRG1P 0x060B070C: the mountains (RBG0) with the sky; the rainbows
         * (NBG1) a quarter faster across. */
        s->rbg0_x = s->nbg0_x;
        s->rbg0_y = s->nbg0_y;
        s->nbg1_x = s->nbg0_x + (s->nbg0_x >> 2);
        s->nbg1_y = s->nbg0_y;
    } else if (stage == 4) {
        /* PRG3P 0x060B08F4: NBG1 at twice the sky's travel, drifting. */
        s->nbg1_x = (s->travel_x >> 2) + s->yaw_x + (int32_t)(tick_count << 14);
        s->nbg1_y = (s->travel_y >> 2) + s->pitch_y + 0x05000000;
    } else if (stage == 10) {
        /* PRG6P 0x060B02AA: the clouds below (RBG0), held between two heights. */
        s->rbg0_x = (s->travel_x >> 3) + s->yaw_x;
        int32_t y = (s->travel_y >> 3) + s->pitch_y + 0x03000000;
        if (y >= 0x07100000)
            y = 0x07100000;
        s->rbg0_y = y >= 0x04000000 ? y : 0;
    }
}

/* vdp_rgb555_lerp (0x0600D4D0): a towards b by t of 256, a channel at a
 * time, with bit 15 set. Green and blue are masked to their bits; red isn't.
 * The game takes the high half of (t << 8) times (difference << 16), which
 * is this product's bits from 8 up. */
static uint16_t rgb555_lerp(uint16_t a, uint16_t b, int32_t t)
{
    uint32_t out = 0x8000;
    a &= 0x7FFF;
    b &= 0x7FFF;
    for (uint32_t mask = 0x001F; mask <= 0x7C00; mask <<= 5) {
        int32_t ca = (int32_t)(a & mask), cb = (int32_t)(b & mask);
        uint32_t c = (uint32_t)(ca + ((t * (cb - ca)) >> 8));
        out |= mask == 0x001F ? c : c & mask;
    }
    return (uint16_t)out;
}

/* The high half of v, as the overlays take it with swap.w and exts.w. */
static int32_t high16(int32_t v)
{
    return (int16_t)((uint32_t)v >> 16);
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

#define PRG_BASE 0x060B0000u
#define CRAM_BASE 0x060CA000u       /* vdp2_cram_shadow */

/* n colours from the overlay's table at src, each from black towards itself
 * (rise) or from itself towards black, by level, into the colour RAM at dst. */
static void fade_table(uint8_t *cram, const uint8_t *prg, uint32_t prg_size, uint32_t src, uint32_t dst,
                       unsigned n, int32_t level, bool rise)
{
    if (src - PRG_BASE + n * 2 > prg_size)
        return;
    for (unsigned i = 0; i < n; i++) {
        uint16_t c = be16(prg + (src - PRG_BASE) + i * 2);
        put16(cram + (dst - CRAM_BASE) + i * 2, rise ? rgb555_lerp(0, c, level) : rgb555_lerp(c, 0, level));
    }
}

void sky_palette_update(struct sky_palette *p, uint8_t *cram, unsigned stage, const uint8_t *prg,
                        uint32_t prg_size, uint32_t tick_count, int32_t rbg0_y, int32_t player_x,
                        int32_t player_z)
{
    int32_t sn, cs;
    if (stage == 0) {
        /* PRG1P 0x060B074A, after the scroll: half of NBG1's palette comes up
         * and goes down again over the first 256 ticks of every 1024... */
        int32_t level = 0;
        if (!(tick_count & 0x0300)) {
            math_sincos((int16_t)((tick_count & 0xFF) << 7), &sn, &cs);
            level = high16((int32_t)((uint32_t)sn << 10));
            if (level >= 0xFF)
                level = 0xFF;
        }
        fade_table(cram, prg, prg_size, 0x060B0930, 0x060CAA00, 0x80, level, true);
        /* ...and its two other quarters change places every 256 ticks. */
        p->alps_phase = (uint16_t)(p->alps_phase + 0x100);
        math_sincos((int16_t)p->alps_phase, &sn, &cs);
        level = high16((int32_t)((uint32_t)sn << 10) >> 1) + 0x80;
        if (level >= 0xFF)
            level = 0xFF;
        fade_table(cram, prg, prg_size, 0x060B0A30, 0x060CAB00, 0x40, level, false);
        fade_table(cram, prg, prg_size, 0x060B0AB0, 0x060CAB80, 0x40, 0xFF - level, false);
    } else if (stage == 4) {
        /* PRG3P 0x060B0694: the mist (16 colours of NBG1's palette) comes in
         * while the player is in one of two parts of the forest (0x060B0808)
         * and goes out elsewhere, breathing every 256 ticks. */
        bool in = false;
        if (player_x >= 0x0D000000)
            in = player_x >= 0x16800000 ? player_x >= 0x195D0000 && player_z >= 0x09BF0000
                                        : player_z < 0x0A000000;
        int32_t level = p->forest_level;
        if (in) {
            level += 2;
            if (level >= 0x7F)
                level = 0x7F;
        } else {
            level -= 2;
            if (level < 0)
                level = 0;
        }
        p->forest_level = (uint8_t)level;
        p->forest_phase = (uint16_t)(p->forest_phase + 0x100);
        math_sincos((int16_t)p->forest_phase, &sn, &cs);
        int32_t half = (int32_t)(((uint32_t)cs << 2) + 0x10000) >> 1;          /* (cos + 1) / 2, 16.16 */
        int32_t swell = (int32_t)(((int64_t)half * (int32_t)((uint32_t)level << 16)) >> 32);
        fade_table(cram, prg, prg_size, 0x060B23F0, 0x060CADE0, 16, (level >> 1) + (swell >> 1), true);
    } else if (stage == 10) {
        /* PRG6P 0x060B02E2: the storm (NBG0's palette) goes out as RBG0
         * scrolls down from 0x640 to its canyon. */
        int32_t level = high16(rbg0_y) - 0x0640;
        if (level < 0)
            level = 0;
        level <<= 1;
        if (level >= 0xFF)
            level = 0xFF;
        fade_table(cram, prg, prg_size, 0x060B0470, 0x060CA600, 0x100, level, false);
    }
}

/* The tables sky_palette_update fades into the colour RAM. */
static const struct {
    uint8_t stage;
    uint32_t src, dst;
    uint16_t n;
} fades[] = {
    { 0, 0x060B0930, 0x060CAA00, 0x80 }, { 0, 0x060B0A30, 0x060CAB00, 0x40 }, { 0, 0x060B0AB0, 0x060CAB80, 0x40 },
    { 4, 0x060B23F0, 0x060CADE0, 16 },
    { 10, 0x060B0470, 0x060CA600, 0x100 },
};

void sky_palette_lit(uint8_t lit[256], const uint8_t *cram, unsigned first, unsigned stage,
                     const uint8_t *prg, uint32_t prg_size)
{
    for (unsigned i = 0; i < 256; i++)
        lit[i] = (first + i) * 2 + 2 <= 0x1000 && (be16(cram + (first + i) * 2) & 0x7FFF) != 0;
    for (unsigned k = 0; k < sizeof fades / sizeof fades[0]; k++) {
        if (fades[k].stage != stage || !prg || fades[k].src - PRG_BASE + fades[k].n * 2u > prg_size)
            continue;
        unsigned at = (fades[k].dst - CRAM_BASE) / 2;
        for (unsigned i = 0; i < fades[k].n; i++)
            if (at + i >= first && at + i < first + 256)
                lit[at + i - first] = (be16(prg + (fades[k].src - PRG_BASE) + i * 2) & 0x7FFF) != 0;
    }
}
