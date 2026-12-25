#include "panel.h"

#include <stdio.h>
#include <string.h>

#include "be.h"
#include "live.h"
#include "mtx.h"
#include "stage.h"

/* The dots' colours: the stars, the sky (a row for each band of its height, from no cloud
 * to the lightest), the sky seen through the glass, the glass's rim, then what the
 * sprites and the lettering need. */
enum {
    BANDS = 8, CLOUDS = 8, GLASS_CLOUDS = 3,
    STAR = PANEL_STAR,
    SKY = PANEL_STAR + PANEL_TWINKLES,
    GLASS = SKY + BANDS * CLOUDS,
    RIM = GLASS + BANDS * GLASS_CLOUDS, RIMS = 3,
    MOON = RIM + RIMS, MOONS = 6,
    OTHERS = MOON + MOONS,
};

#define RGB(r, g, b) ((uint16_t)((r) | (g) << 5 | (b) << 10))

/* sprite_texture_table entries (1-based) */
enum {
    BIG_DIGIT = 1, TIMES = 24, GAUGE = 31, GAUGE_FILL = 32, IDEYA = 54, ARROW = 61, FRAME = 62,
    FRAME_BACK = 64, ARROW_DIGIT = 65, ORB = 75, CAPTURE = 79, STAR_CHIP = 99,
};

/* ---- colours --------------------------------------------------------------- */

static uint16_t mix(uint16_t a, uint16_t b, int t, int of)
{
    unsigned out = 0;
    for (int sh = 0; sh < 15; sh += 5) {
        int x = a >> sh & 31, y = b >> sh & 31;
        out |= (unsigned)(x + (y - x) * t / of) << sh;
    }
    return (uint16_t)out;
}

/* The number of a colour: a new one's, or the nearest there is once all are taken. */
static uint8_t colour(struct panel *p, uint16_t c)
{
    unsigned best = OTHERS, least = ~0u;
    for (unsigned i = OTHERS; i < p->n_colours; i++) {
        unsigned away = 0;
        for (int sh = 0; sh < 15; sh += 5) {
            int d = (c >> sh & 31) - (p->colours[i] >> sh & 31);
            away += (unsigned)(d * d);
        }
        if (away < least) {
            least = away;
            best = i;
        }
    }
    if (least && p->n_colours < 256) {
        best = p->n_colours++;
        p->colours[best] = c;
    }
    return (uint8_t)best;
}

/* The colour numbers of a palette's 16 dots; key tells one from another. */
static struct panel_palette *new_palette(struct panel *p, uint32_t key)
{
    enum { MOST = sizeof p->palettes / sizeof p->palettes[0] };
    struct panel_palette *pal = &p->palettes[p->n_palettes < MOST ? p->n_palettes++ : MOST - 1];
    pal->key = key;
    return pal;
}

/* NULL if it has none yet. */
static const uint8_t *find_palette(const struct panel *p, uint32_t key)
{
    for (unsigned i = 0; i < p->n_palettes; i++)
        if (p->palettes[i].key == key)
            return p->palettes[i].dot;
    return NULL;
}

/* Keys: a sprite's colours are its CMDCOLR. */
enum { DIM = 0x10000, WHITE_LETTERS = 0x20000, GOLD_LETTERS, NAME_COLOURS, LINE_COLOURS, SCORE_COLOURS };

/* ---- the night sky --------------------------------------------------------- */

static void sky_colours(struct panel *p)
{
    /* down the sky: the night, and its clouds where they are lightest */
    static const struct { uint8_t at; uint16_t night, cloud; } steps[] = {
        { 0, RGB(1, 1, 7), RGB(9, 11, 26) },     { 3, RGB(4, 2, 14), RGB(17, 11, 28) },
        { 5, RGB(9, 3, 18), RGB(26, 13, 27) },   { BANDS - 1, RGB(17, 5, 19), RGB(31, 20, 23) },
    };
    for (int band = 0, k = 0; band < BANDS; band++) {
        if (band > steps[k + 1].at)
            k++;
        int t = band - steps[k].at, of = steps[k + 1].at - steps[k].at;
        uint16_t night = mix(steps[k].night, steps[k + 1].night, t, of);
        uint16_t cloud = mix(steps[k].cloud, steps[k + 1].cloud, t, of);
        for (int i = 0; i < CLOUDS; i++)
            p->colours[SKY + band * CLOUDS + i] = mix(night, cloud, i, CLOUDS - 1);
        for (int i = 0; i < GLASS_CLOUDS; i++)
            p->colours[GLASS + band * GLASS_CLOUDS + i] =
                mix(mix(night, cloud, i, GLASS_CLOUDS + 1), RGB(3, 1, 10), 5, 8);
    }
    /* the rim's gold, as the game's frames have it, and the moon's */
    p->colours[RIM] = RGB(31, 27, 11);
    p->colours[RIM + 1] = RGB(25, 16, 4);
    p->colours[RIM + 2] = RGB(13, 7, 5);
    for (int i = 0; i < MOONS; i++)
        p->colours[MOON + i] = mix(RGB(20, 12, 6), RGB(31, 31, 20), i, MOONS - 1);
}

/* value in 256ths, to a whole number: up or down by where the dot is, so that the steps
 * between colours don't show. */
static int dither(int value, int x, int y)
{
    static const uint8_t order[4][4] = { {0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5} };
    return (value + order[y & 3][x & 3] * 16 + 8) >> 8;
}

static uint8_t sky_dot(const struct panel_art *art, int x, int y, int glass)
{
    int cloud = art->cloud[y][x], steps = glass ? GLASS_CLOUDS : CLOUDS;
    int band = dither(y * (BANDS - 1) * 256 / (PANEL_H - 1), x, y);
    int light = dither(cloud * (steps - 1) * 256 / 255, x + 2, y + 1);
    return (uint8_t)((glass ? GLASS : SKY) + band * steps + light);
}

/* The moon of the title: a crescent, lit from below. */
static void draw_moon(struct panel *p)
{
    enum { X = 227, Y = 23, R = 21, HOLE_X = 219, HOLE_Y = 17, HOLE_R = 19 };
    for (int y = Y - R; y <= Y + R; y++)
        for (int x = X - R; x <= X + R; x++) {
            int in = 0;                         /* of 16 points in the dot */
            for (int k = 0; k < 16; k++) {
                int u = 8 * x + 2 * (k & 3) - 3, v = 8 * y + 2 * (k >> 2) - 3;
                int a = (u - 8 * X) * (u - 8 * X) + (v - 8 * Y) * (v - 8 * Y);
                int b = (u - 8 * HOLE_X) * (u - 8 * HOLE_X) + (v - 8 * HOLE_Y) * (v - 8 * HOLE_Y);
                in += a < 64 * R * R && b >= 64 * HOLE_R * HOLE_R;
            }
            if (in < 5)
                continue;
            int light = in < 11 ? 0 : 256 + (x - X + y - Y + R) * (MOONS - 2) * 256 / (2 * R + 8);
            light = light < 0 ? 0 : light > (MOONS - 1) * 256 ? (MOONS - 1) * 256 : light;
            p->sky[y][x] = (uint8_t)(MOON + dither(light, x, y));
        }
}

static void draw_stars(struct panel *p)
{
    /* They keep their places: the same numbers each time. */
    uint32_t seed = 0x4E694748;
    for (int i = 0; i < 80; i++) {
        seed = seed * 1103515245u + 12345u;
        int x = seed >> 16 & 255;
        seed = seed * 1103515245u + 12345u;
        int y = (int)((seed >> 16 & 0x7FFF) % 150), arm = i % 11 == 0 ? 2 : i % 5 == 0;
        for (int d = -arm; d <= arm; d++)
            for (int down = 0; down < 2; down++) {
                int u = down ? x : x + d, v = down ? y + d : y;
                if (u >= 0 && u < PANEL_W && v >= 0 && p->art->cloud[v][u] < 40)
                    p->sky[v][u] = (uint8_t)(STAR + i % PANEL_TWINKLES);
            }
    }
}

/* A pane of dark glass with a gold rim and cut corners. */
static void draw_pane(struct panel *p, struct panel_rect r)
{
    enum { CUT = 5 };
    for (int v = 0; v < r.h; v++)
        for (int u = 0; u < r.w; u++) {
            int side = u < r.w - 1 - u ? u : r.w - 1 - u, end = v < r.h - 1 - v ? v : r.h - 1 - v;
            int corner = side + end - CUT, edge = side < end ? side : end;
            if (corner < edge)
                edge = corner;
            if (edge < 0)
                continue;
            int low = v > r.h / 2;
            p->sky[r.y + v][r.x + u] = edge == 0 ? (uint8_t)(RIM + 2) : edge == 1 ? (uint8_t)(RIM + low) :
                                       sky_dot(p->art, r.x + u, r.y + v, 1);
        }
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

static const uint8_t *sprite_colours(struct panel *p, const struct stage_play *sp, uint32_t key)
{
    const uint8_t *known = find_palette(p, key);
    if (known)
        return known;
    struct panel_palette *pal = new_palette(p, key);
    const uint8_t *src = sp->tex.vram + (key & 0xFFFF) * 8;
    for (unsigned i = 1; i < 16; i++) {
        uint16_t c = be16(src + 2 * i) & 0x7FFF;
        pal->dot[i] = colour(p, key & DIM ? mix(c, RGB(6, 3, 14), 3, 4) : c);
    }
    return pal->dot;
}

/* The first `show` dots across of a picture of 4-bit dots, w wide. */
static void picture(struct panel *p, const uint8_t *src, const uint8_t *colours, int x, int y, int w, int h, int show)
{
    if (!colours)
        return;
    for (int v = 0; v < h; v++)
        for (int u = 0; u < w && u < show; u++) {
            unsigned dot = src[v * w / 2 + u / 2] >> (u & 1 ? 0 : 4) & 15;
            if (dot && x + u >= 0 && x + u < PANEL_W && y + v < PANEL_H)
                p->dots[y + v][x + u] = colours[dot];
        }
}

/* Up to w dots of a sprite's width. */
static void sprite_part(struct panel *p, const struct stage_play *sp, unsigned id, int x, int y, int w, unsigned dim)
{
    if (id > sp->tex.n_sprite)
        return;
    const struct tex_entry *e = &sp->tex.sprite[id - 1];
    picture(p, sp->tex.vram + e->srca * 8, sprite_colours(p, sp, e->colr | dim), x, y,
            (e->size >> 8 & 63) * 8, e->size & 255, w);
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

/* In the game's capitals; letters written small are gold. */
static void text(struct panel *p, int x, int y, const char *s)
{
    for (; *s; s++, x += PANEL_LETTER_W) {
        int white = *s < 'a' || *s > 'z';
        unsigned letter = panel_letter(white ? *s : (char)(*s - 'a' + 'A'));
        if (letter)
            picture(p, p->art->letters[letter], find_palette(p, white ? WHITE_LETTERS : GOLD_LETTERS), x, y,
                    PANEL_LETTER_W, PANEL_LETTER_H, PANEL_LETTER_W);
    }
}

static void centred(struct panel *p, int y, const char *s)
{
    text(p, (PANEL_W - PANEL_LETTER_W * (int)strlen(s)) / 2, y, s);
}

/* ---- the parts ------------------------------------------------------------- */

enum part { TITLE, CHIPS, TIME, SCORE, STARS, IDEYAS, DASH, GUIDE };
_Static_assert(GUIDE + 1 == PANEL_PARTS, "a rectangle and a value for each part");

/* The panes behind them, and what each may draw on. */
static const struct panel_rect panes[] = {
    { 4, 50, 156, 38 }, { 164, 50, 88, 38 },        /* score, time */
    { 4, 91, 122, 40 }, { 130, 91, 122, 40 },       /* chips, stars and dash */
    { 4, 146, 248, 45 },                            /* the guide */
};
static const struct panel_rect places[PANEL_PARTS] = {
    [TITLE] = { 0, 1, 256, 48 },    [CHIPS] = { 12, 95, 106, 32 }, [TIME] = { 170, 52, 76, 34 },
    [SCORE] = { 10, 52, 144, 34 },  [STARS] = { 136, 94, 110, 23 }, [IDEYAS] = { 40, 131, 176, 15 },
    [DASH] = { 138, 117, 106, 10 }, [GUIDE] = { 6, 148, 244, 41 },
};

#define NO_TIME 0xFFFFu

static uint32_t value_of(const struct stage_play *sp, enum part part)
{
    const struct live_state *l = &sp->live;
    switch (part) {
    case TITLE:  return (uint32_t)sp->gs.stage << 8 | (uint8_t)sp->mare;
    case CHIPS:  return sp->chips_held | (sp->chips_needed > 0 ? 0 : 0x100);
    case TIME:   return player_is_child(sp) ? NO_TIME : (uint32_t)(sp->gs.time_left + 59) / 60;
    case SCORE:  return l->status == LIVE_CLEAR ? score_total(sp) : (uint32_t)sp->score.points;
    case STARS:  return sp->stars_held;
    case IDEYAS: return (uint32_t)(uint8_t)sp->mare << 1 | (sp->dualized > 0);
    case DASH:   return sp->dash_stock;
    case GUIDE:  return (uint32_t)l->status << 16 | (l->acrobat_ticks ? 0x8000u : 0) |
                        (player_is_child(sp) ? 0x4000u : 0) | (sp->night.fallen ? 0x2000u : 0) |
                        (sp->chips_needed > 0 ? (uint32_t)sp->chips_needed : 0);
    }
    return 0;
}

static void draw_guide(struct panel *p, const struct stage_play *sp)
{
    enum { TOP = 146, LINE = 13 };
    const struct live_state *l = &sp->live;
    char line[40];
    switch (l->status) {
    case LIVE_PAUSED:
        centred(p, TOP, player_is_child(sp) ? "D-PAD walk | A B Y jump" : "D-PAD steer | A B Y dash");
        centred(p, TOP + LINE, player_is_child(sp) ? "the palace is near" : "L R tricks | LOOP attack");
        break;
    case LIVE_NIGHT_OVER:
    case LIVE_CLEAR:
        centred(p, TOP, l->status == LIVE_CLEAR ? "^ STAGE CLEAR ^" : "NIGHT OVER");
        snprintf(line, sizeof line, "%u rings | %u enemies", l->rings, l->enemies);
        centred(p, TOP + LINE, line);
        break;
    default:
        if (player_is_child(sp)) {
            centred(p, TOP, sp->night.fallen ? "FLEE THE ALARM CLOCK!" : "WALK TO THE IDEYA PALACE");
            centred(p, TOP + LINE, sp->night.fallen ? "back to the ideya palace" : "to become nights");
        } else if (l->acrobat_ticks) {
            centred(p, TOP, "^ ACROBAT TIME ^");
            centred(p, TOP + LINE, "tap L or R for tricks");
        } else if (sp->chips_needed > 0) {
            snprintf(line, sizeof line, "%d MORE BLUE CHIPS", (int)sp->chips_needed);
            centred(p, TOP, line);
            centred(p, TOP + LINE, "for the ideya capture");
        } else {
            centred(p, TOP, "^ IDEYA FREED ^");
            centred(p, TOP + LINE, "return to the palace");
        }
    }
    centred(p, TOP + 2 * LINE, l->status == LIVE_PAUSED ? "START resume | SELECT dream" :
                                   l->status == LIVE_PLAYING ? "START pause | SELECT dream" : "START scores | SELECT dream");
}

static void draw_title(struct panel *p, const struct stage_play *sp)
{
    unsigned dream = sp->gs.stage / 2u;
    char mare[2] = { (char)('1' + sp->mare), 0 };
    if (dream < PANEL_DREAMS) {
        const struct panel_name *n = &p->art->name[dream];
        const struct panel_line *l = &p->art->line[dream];
        picture(p, n->dots, find_palette(p, NAME_COLOURS), 4 + (PANEL_NAME_W - n->w) / 2, 2 + (32 - n->h) / 2 + 3,
                n->w, n->h, n->w);
        picture(p, l->dots, find_palette(p, LINE_COLOURS), 4 + (PANEL_NAME_W - l->w) / 2, 40, l->w, l->h, l->w);
    }
    text(p, 203, 6, "mare");             /* in the moon's arms */
    text(p, 215, 17, mare);
}

static void draw_part(struct panel *p, const struct stage_play *sp, enum part part, uint32_t value)
{
    const int x = places[part].x, y = places[part].y;
    switch (part) {
    case TITLE:
        draw_title(p, sp);
        break;
    case CHIPS:             /* the Saturn's own: the chips held go into the Capture */
        sprite(p, sp, FRAME, x, y);
        sprite(p, sp, FRAME + 1, x + 66, y);
        sprite(p, sp, ORB, x + 6, y + 5);
        sprite(p, sp, CAPTURE, x + 72, y + 2);
        sprite(p, sp, ARROW, x + 29, y + 4);
        number(p, sp, ARROW_DIGIT, value & 0xFF, x + ((value & 0xFF) > 9 ? 60 : 57), y + 8, 11, 1);
        break;
    case TIME:
        text(p, x + 22, y - 3, "time");
        if (value != NO_TIME)
            number(p, sp, BIG_DIGIT, value, x + (value > 99 ? 62 : 54), y + 13, 16, 1);
        break;
    case SCORE:
        text(p, x + 52, y - 3, "score");
        number(p, sp, BIG_DIGIT, value, x + 128, y + 13, 16, 7);
        break;
    case STARS:
        sprite(p, sp, STAR_CHIP, x + 6, y + 1);
        sprite(p, sp, TIMES, x + 34, y + 4);
        number(p, sp, BIG_DIGIT, value, x + 98, y + 2, 16, 3);
        break;
    case IDEYAS:            /* the four to bring back, and the child's own */
        for (int i = 0; i < 5; i++) {
            int back = i == 4 || i < sp->mare || (i == sp->mare && sp->dualized > 0);
            sprite_part(p, sp, IDEYA + (unsigned)i, x + 40 * i, y, 16, back ? 0 : DIM);
        }
        break;
    case DASH:
        sprite(p, sp, GAUGE, x, y);
        for (unsigned at = 0; at < value && at < 100; at += 8)
            sprite_part(p, sp, GAUGE_FILL, x + 2 + (int)at, y + 3, (int)(value - at), 0);
        break;
    case GUIDE:
        draw_guide(p, sp);
        break;
    }
}

/* ---- the panel ------------------------------------------------------------- */

static void palette_of(struct panel *p, uint32_t key, const uint16_t from[16], int gold)
{
    struct panel_palette *pal = new_palette(p, key);
    for (int i = 1; i < 16; i++)
        pal->dot[i] = colour(p, gold ? mix(RGB(9, 3, 4), RGB(31, 27, 10), from[i] & 31, 31) : from[i]);
}

/* Every colour any part may come to need: the backend sends them once. */
static void take_colours(struct panel *p, const struct stage_play *sp)
{
    static const uint8_t plain[] = { BIG_DIGIT, TIMES, GAUGE, GAUGE_FILL, ARROW, ARROW_DIGIT, FRAME, FRAME + 1,
                                     ORB, CAPTURE, STAR_CHIP };
    const struct panel_art *art = p->art;
    unsigned dream = sp->gs.stage / 2u % PANEL_DREAMS;
    palette_of(p, WHITE_LETTERS, art->letter_colours, 0);
    palette_of(p, GOLD_LETTERS, art->letter_colours, 1);
    palette_of(p, NAME_COLOURS, art->name[dream].colours, 0);
    palette_of(p, LINE_COLOURS, art->line[dream].colours, 0);
    for (unsigned i = 0; i < sizeof plain; i++)
        if (plain[i] <= sp->tex.n_sprite)
            sprite_colours(p, sp, sp->tex.sprite[plain[i] - 1].colr);
    for (unsigned i = 0; i < 10 && IDEYA + 4 <= sp->tex.n_sprite; i++)
        sprite_colours(p, sp, sp->tex.sprite[IDEYA + i % 5 - 1].colr | (i < 5 ? 0 : DIM));
}

void panel_init(struct panel *p, const struct stage_play *sp, const struct panel_art *art)
{
    memset(p, 0, sizeof *p);
    p->art = art;
    p->n_colours = OTHERS;
    sky_colours(p);
    panel_twinkle(&p->colours[STAR], 0);
    for (int y = 0; y < PANEL_H; y++)
        for (int x = 0; x < PANEL_W; x++)
            p->sky[y][x] = sky_dot(art, x, y, 0);
    draw_stars(p);
    draw_moon(p);
    if (sp) {
        for (unsigned i = 0; i < sizeof panes / sizeof panes[0]; i++)
            draw_pane(p, panes[i]);
        take_colours(p, sp);
    }
    memcpy(p->dots, p->sky, sizeof p->dots);
    if (sp) {
        for (unsigned i = 0; i < PANEL_PARTS; i++)
            p->shown[i] = ~value_of(sp, (enum part)i);
        panel_draw(p, sp);
    }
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

/* ---- the best scores ------------------------------------------------------- */

void panel_scores_init(struct panel *p, const struct panel_art *art)
{
    panel_init(p, NULL, art);
    draw_pane(p, (struct panel_rect){ 0, 2, PANEL_W, 168 });
}

/* Where a cell of the game's 44 x 28 goes: its columns have gaps that 256 dots have no room for. */
static int score_x(enum score_page page, int x, int y)
{
    enum { HINTS = 26, MARE = 9 };
    static const struct { int8_t from; int16_t at; } totals[] = {
        { 36, 214 }, { 31, 178 }, { 21, 108 }, { 17, 87 }, { 9, 28 }, { 0, -24 },
    };
    if (y >= HINTS)
        return x < 20 ? 20 + (x - 7) * 8 : 116 + (x - 22) * 8;
    if (page == SCORE_BY_MARE)
        return x < 6 ? 3 + (x - 2) * 8 : 10 + (x - 6) % MARE * 8 + (x - 6) / MARE * 60;
    unsigned i = 0;
    while (x < totals[i].from)
        i++;
    return totals[i].at + (x - totals[i].from) * 8;
}

static int score_y(int y)
{
    return y < 6 ? 9 + (y - 2) * 8 : y < 21 ? 30 + (y - 6) * 8 : y < 26 ? 149 + (y - 22) * 8 : 177;
}

void panel_scores(struct panel *p, const struct gmem *mem, const struct score_view *v, enum score_page page)
{
    static score_map map;
    scores_write(map, mem, v, page);
    memcpy(p->dots, p->sky, sizeof p->dots);
    if (page == SCORE_TOTALS && v->dream < PANEL_DREAMS) {
        const struct panel_line *l = &p->art->line[v->dream];
        if (!find_palette(p, LINE_COLOURS))
            palette_of(p, LINE_COLOURS, l->colours, 0);
        picture(p, l->dots, find_palette(p, LINE_COLOURS), (PANEL_W - l->w) / 2, 13, l->w, l->h, l->w);
    }
    for (int y = 0; y < SCORE_ROWS; y++)
        for (int x = 0; x < SCORE_COLUMNS; x++) {
            uint16_t name = map[y][x];
            const uint8_t *cell = name ? score_cell(mem, name) : NULL, *from = score_colours(mem, name);
            if (!cell || !from)
                continue;
            uint32_t key = SCORE_COLOURS + (name >> 12);
            if (!find_palette(p, key)) {
                uint16_t colours[16];
                for (unsigned i = 0; i < 16; i++)
                    colours[i] = be16(from + 2 * i) & 0x7FFF;
                palette_of(p, key, colours, 0);
            }
            picture(p, cell, find_palette(p, key), score_x(page, x, y), score_y(y), 8, 8, 8);
        }
    p->n_changed = 1;
    p->changed[0] = (struct panel_rect){ 0, 0, PANEL_W, PANEL_H };
}
