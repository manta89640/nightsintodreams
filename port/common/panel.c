#include "panel.h"

#include <stdio.h>
#include <string.h>

#include "be.h"
#include "live.h"
#include "mtx.h"
#include "stage.h"

/* The dots' colours: the sky from the top down, then what is in it, the text,
 * and a bank of 16 for each palette the sprites use. */
enum {
    SKY = 0, SKY_STEPS = 48,
    CLOUD = 48,                             /* far, near */
    STAR = PANEL_STAR,
    MOON = 54,
    TEXT, SHADE, LABEL,
    BANKS = 64, BANK_MAX = (256 - BANKS) / 16,
};
#define DIM 0x8000u                         /* a bank with its colours darkened */

#define RGB(r, g, b) ((uint16_t)((r) | (g) << 5 | (b) << 10))

/* sprite_texture_table entries (1-based) */
enum {
    BIG_DIGIT = 1, TIMES = 24, GAUGE = 31, GAUGE_FILL = 32, IDEYA = 54, ARROW = 61, FRAME = 62,
    FRAME_BACK = 64, ARROW_DIGIT = 65, ORB = 75, CAPTURE = 79, STAR_CHIP = 99,
};

static const char *const dreams[] = {
    "SPRING VALLEY", "FROZEN BELL", "MYSTIC FOREST", "SPLASH GARDEN", "SOFT MUSEUM", "STICK CANYON",
};

/* ---- the night sky --------------------------------------------------------- */

static uint16_t mix(uint16_t a, uint16_t b, int t, int of)
{
    unsigned out = 0;
    for (int sh = 0; sh < 15; sh += 5) {
        int x = a >> sh & 31, y = b >> sh & 31;
        out |= (unsigned)(x + (y - x) * t / of) << sh;
    }
    return (uint16_t)out;
}

static int inside(int x, int y, int cx, int cy, int r)
{
    return (x - cx) * (x - cx) + (y - cy) * (y - cy) < r * r;
}

static uint8_t sky_dot(int x, int y)
{
    /* Rolling banks of cloud: round tops, side by side. */
    static const uint8_t near_tops[][2] = { {8, 30}, {52, 22}, {92, 32}, {140, 24}, {184, 30}, {226, 23}, {255, 31} };
    static const uint8_t far_tops[][2] = { {28, 26}, {74, 33}, {118, 27}, {164, 34}, {206, 27}, {246, 30} };
    for (unsigned i = 0; i < sizeof near_tops / sizeof near_tops[0]; i++)
        if (inside(x, y, near_tops[i][0], 178, near_tops[i][1]))
            return CLOUD + 1;
    for (unsigned i = 0; i < sizeof far_tops / sizeof far_tops[0]; i++)
        if (inside(x, y, far_tops[i][0], 168, far_tops[i][1]))
            return CLOUD;
    if (y >= 168)
        return CLOUD + 1;
    if (inside(x, y, 150, 40, 17) && !inside(x, y, 158, 35, 15))
        return MOON;
    return (uint8_t)(SKY + y * SKY_STEPS / 168);
}

static void draw_sky(struct panel *p)
{
    for (int y = 0; y < PANEL_H; y++)
        for (int x = 0; x < PANEL_W; x++)
            p->sky[y][x] = sky_dot(x, y);
    /* The stars keep their places: the same numbers each time. */
    uint32_t seed = 0x4E694748;
    for (int i = 0; i < 70; i++) {
        seed = seed * 1103515245u + 12345u;
        int x = seed >> 16 & 255;
        seed = seed * 1103515245u + 12345u;
        int y = (int)((seed >> 16 & 0x7FFF) % 132), big = i % 9 == 0;
        for (int k = 0; k < (big ? 5 : 1); k++) {
            static const int8_t cross[5][2] = { {0, 0}, {-1, 0}, {1, 0}, {0, -1}, {0, 1} };
            int u = x + cross[k][0], v = y + cross[k][1];
            if (u >= 0 && u < PANEL_W && v >= 0 && p->sky[v][u] < SKY + SKY_STEPS)
                p->sky[v][u] = (uint8_t)(STAR + i % PANEL_TWINKLES);
        }
    }
    memcpy(p->dots, p->sky, sizeof p->dots);
}

void panel_twinkle(uint16_t colours[PANEL_TWINKLES], unsigned tick)
{
    for (unsigned i = 0; i < PANEL_TWINKLES; i++) {
        int32_t sn, cs;
        math_sincos((int16_t)(tick * (180 + 70 * i) + i * 0x4000), &sn, &cs);
        colours[i] = mix(RGB(13, 11, 24), RGB(31, 31, 29), (sn >> 6) + 0x100, 0x200);
    }
}

/* ---- sprites and text ------------------------------------------------------ */

static unsigned bank_of(struct panel *p, const struct stage_play *sp, unsigned colr)
{
    unsigned k = 0;
    while (k < p->n_banks && p->bank_colr[k] != colr)
        k++;
    if (k == p->n_banks && k < BANK_MAX) {
        const uint8_t *src = sp->tex.vram + (colr & ~DIM) * 8;
        for (unsigned i = 0; i < 16; i++) {
            uint16_t c = be16(src + 2 * i) & 0x7FFF;
            p->colours[BANKS + 16 * k + i] = colr & DIM ? mix(c, RGB(5, 3, 13), 3, 4) : c;
        }
        p->bank_colr[p->n_banks++] = (uint16_t)colr;
    }
    return k < BANK_MAX ? k : 0;
}

/* Up to w dots of a sprite's width. */
static void sprite_part(struct panel *p, const struct stage_play *sp, unsigned id, int x, int y, int w, unsigned dim)
{
    if (id > sp->tex.n_sprite)
        return;
    const struct tex_entry *e = &sp->tex.sprite[id - 1];
    int full = (e->size >> 8 & 63) * 8, h = e->size & 255;
    const uint8_t *src = sp->tex.vram + e->srca * 8;
    unsigned base = BANKS + 16 * bank_of(p, sp, e->colr | dim);
    for (int v = 0; v < h; v++)
        for (int u = 0; u < full && u < w; u++) {
            unsigned dot = src[v * full / 2 + u / 2] >> (u & 1 ? 0 : 4) & 15;
            if (dot && x + u < PANEL_W && y + v < PANEL_H)
                p->dots[y + v][x + u] = (uint8_t)(base + dot);
        }
}

static void sprite(struct panel *p, const struct stage_play *sp, unsigned id, int x, int y)
{
    sprite_part(p, sp, id, x, y, PANEL_W, 0);
}

static void number(struct panel *p, const struct stage_play *sp, unsigned first, unsigned value,
                   int right, int y, int pitch, int digits)
{
    do {
        right -= pitch;
        sprite(p, sp, first + value % 10, right, y);
        value /= 10;
    } while (--digits > 0 || value);
}

static void text(struct panel *p, int x, int y, uint8_t colour, const char *s)
{
    for (; *s; s++, x += 8) {
        unsigned c = (uint8_t)*s - p->font.first;
        if (c >= p->font.count || x + 9 > PANEL_W)
            continue;
        for (int shade = 1; shade >= 0; shade--)
            for (int v = 0; v < 8; v++)
                for (int u = 0; u < 8; u++)
                    if (p->font.dots[c * 8 + (unsigned)v] >> u & 1)
                        p->dots[y + v + shade][x + u + shade] = shade ? SHADE : colour;
    }
}

static void centred(struct panel *p, int y, uint8_t colour, const char *s)
{
    text(p, (PANEL_W - 8 * (int)strlen(s)) / 2, y, colour, s);
}

/* ---- the parts ------------------------------------------------------------- */

enum part { TITLE, CHIPS, TIME, SCORE, STARS, IDEYAS, DASH, GUIDE };
_Static_assert(GUIDE + 1 == PANEL_PARTS, "a rectangle and a value for each part");

static const struct panel_rect places[PANEL_PARTS] = {
    [TITLE] = { 8, 6, 240, 10 },   [CHIPS] = { 12, 24, 104, 32 }, [TIME] = { 188, 22, 60, 36 },
    [SCORE] = { 12, 66, 118, 34 }, [STARS] = { 156, 72, 92, 26 }, [IDEYAS] = { 52, 108, 152, 16 },
    [DASH] = { 36, 129, 184, 10 }, [GUIDE] = { 0, 146, 256, 44 },
};

static uint32_t value_of(const struct stage_play *sp, enum part part)
{
    const struct live_state *l = &sp->live;
    switch (part) {
    case TITLE:  return (uint32_t)sp->gs.stage << 8 | (uint8_t)sp->mare;
    case CHIPS:  return sp->chips_held | (sp->chips_needed > 0 ? 0 : 0x100);
    case TIME:   return (uint32_t)(sp->gs.time_left + 59) / 60;
    case SCORE:  return l->status == LIVE_CLEAR ? score_total(sp) : (uint32_t)sp->score.points;
    case STARS:  return sp->stars_held;
    case IDEYAS: return (uint32_t)(uint8_t)sp->mare << 1 | (sp->dualized > 0);
    case DASH:   return sp->dash_stock;
    case GUIDE:  return (uint32_t)l->status << 16 | (l->acrobat_ticks ? 0x8000u : 0) |
                        (sp->chips_needed > 0 ? (uint32_t)sp->chips_needed : 0);
    }
    return 0;
}

static void draw_guide(struct panel *p, const struct stage_play *sp)
{
    const struct live_state *l = &sp->live;
    char line[40];
    switch (l->status) {
    case LIVE_PAUSED:
        centred(p, 147, LABEL, "PAUSED");
        centred(p, 158, TEXT, "D-pad steer   A B Y dash");
        centred(p, 168, TEXT, "L R tricks   Loop to attack");
        centred(p, 180, TEXT, "Start resume  Select dream");
        return;
    case LIVE_TIMEOUT:
    case LIVE_CLEAR:
        centred(p, 147, LABEL, l->status == LIVE_CLEAR ? "STAGE CLEAR!" : "TIME UP!");
        snprintf(line, sizeof line, "%u rings   %u enemies", l->rings, l->enemies);
        centred(p, 161, TEXT, line);
        centred(p, 180, TEXT, "Start retry   Select dream");
        return;
    default:
        break;
    }
    if (l->acrobat_ticks) {
        centred(p, 150, LABEL, "ACROBAT TIME!");
        centred(p, 162, TEXT, "Tap L or R for tricks");
    } else if (sp->chips_needed > 0) {
        snprintf(line, sizeof line, "%d more blue chips", (int)sp->chips_needed);
        centred(p, 150, LABEL, line);
        centred(p, 162, TEXT, "for the Ideya Capture");
    } else {
        centred(p, 150, LABEL, "IDEYA FREED!");
        centred(p, 162, TEXT, "Return to the palace");
    }
    centred(p, 180, TEXT, "Start pause   Select dream");
}

static void draw_part(struct panel *p, const struct stage_play *sp, enum part part, uint32_t value)
{
    const int x = places[part].x, y = places[part].y;
    char line[16];
    switch (part) {
    case TITLE:
        text(p, x, y, TEXT, sp->gs.stage / 2 < 6 ? dreams[sp->gs.stage / 2] : "");
        snprintf(line, sizeof line, "MARE %d/4", sp->mare + 1);
        text(p, x + 239 - 8 * (int)strlen(line), y, LABEL, line);
        break;
    case CHIPS:             /* the Saturn's own: the chips held go into the Capture */
        sprite(p, sp, FRAME_BACK, x + 2, y + 1);
        sprite(p, sp, FRAME_BACK, x + 66, y + 1);
        sprite(p, sp, FRAME, x, y);
        sprite(p, sp, FRAME + 1, x + 64, y);
        sprite(p, sp, ORB, x + 6, y + 6);
        sprite(p, sp, CAPTURE, x + 70, y + 3);
        sprite(p, sp, ARROW, x + 28, y + 5);
        number(p, sp, ARROW_DIGIT, value & 0xFF, x + ((value & 0xFF) > 9 ? 59 : 56), y + 9, 11, 1);
        break;
    case TIME:
        text(p, x + 27, y, LABEL, "TIME");
        number(p, sp, BIG_DIGIT, value, x + 60, y + 12, 16, 1);
        break;
    case SCORE:
        text(p, x, y, LABEL, "SCORE");
        number(p, sp, BIG_DIGIT, value, x + 112, y + 12, 16, 7);
        break;
    case STARS:
        sprite(p, sp, STAR_CHIP, x, y);
        sprite(p, sp, TIMES, x + 28, y + 6);
        number(p, sp, BIG_DIGIT, value, x + 92, y + 2, 16, 3);
        break;
    case IDEYAS:            /* the four to bring back, and the child's own */
        for (int i = 0; i < 5; i++) {
            int back = i == 4 || i < sp->mare || (i == sp->mare && sp->dualized > 0);
            sprite_part(p, sp, IDEYA + (unsigned)i, x + 34 * i, y + 1, 16, back ? 0 : DIM);
        }
        break;
    case DASH:
        text(p, x, y + 1, LABEL, "DASH");
        sprite(p, sp, GAUGE, x + 40, y);
        for (unsigned at = 0; at < value && at < 100; at += 8)
            sprite_part(p, sp, GAUGE_FILL, x + 42 + (int)at, y + 3, (int)(value - at), 0);
        break;
    case GUIDE:
        draw_guide(p, sp);
        break;
    }
}

void panel_init(struct panel *p, const struct stage_play *sp, const struct panel_font *font)
{
    memset(p, 0, sizeof *p);
    p->font = *font;
    for (int i = 0; i < SKY_STEPS; i++)
        p->colours[SKY + i] = i < 30 ? mix(RGB(2, 1, 9), RGB(10, 4, 19), i, 30)
                                     : mix(RGB(10, 4, 19), RGB(23, 9, 20), i - 30, SKY_STEPS - 30);
    p->colours[CLOUD] = RGB(11, 5, 17);
    p->colours[CLOUD + 1] = RGB(5, 3, 13);
    p->colours[MOON] = RGB(31, 28, 18);
    p->colours[TEXT] = RGB(31, 31, 31);
    p->colours[SHADE] = RGB(2, 1, 6);
    p->colours[LABEL] = RGB(31, 25, 9);
    panel_twinkle(&p->colours[STAR], 0);
    draw_sky(p);
    for (unsigned i = 0; sp && i < PANEL_PARTS; i++)
        p->shown[i] = ~value_of(sp, (enum part)i);
    if (sp)
        panel_draw(p, sp);          /* gives every palette its bank */
    p->n_changed = 1;
    p->changed[0] = (struct panel_rect){ 0, 0, PANEL_W, PANEL_H };
}

void panel_draw(struct panel *p, const struct stage_play *sp)
{
    p->n_changed = 0;
    for (unsigned i = 0; i < PANEL_PARTS; i++) {
        uint32_t value = value_of(sp, (enum part)i);
        if (value == p->shown[i])
            continue;
        p->shown[i] = value;
        const struct panel_rect r = places[i];
        for (int y = r.y; y < r.y + r.h; y++)
            memcpy(&p->dots[y][r.x], &p->sky[y][r.x], (size_t)r.w);
        draw_part(p, sp, (enum part)i, value);
        p->changed[p->n_changed++] = places[i];
    }
}
