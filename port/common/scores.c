#include "scores.h"

#include <string.h>

#include "be.h"
#include "mtx.h"

/* In 0NIGHTS */
#define FIRST_SCORES  0x0604B93Cu        /* d_0604B93C: a new save's, ENTRY_BYTES each */
#define GRADE_LIMITS  0x0601D210u        /* per dream: the scores of its mares, and at 5 the whole dream's */
#define GRADE_PARTS   0x0601D1F8u        /* how much of it each grade takes, 16.16 */
#define GAME_NAMES    0x06046AB4u        /* "SONIC" and so on */
#define MULTIPLIERS   0x06046E18u        /* "*1.0" to "*2.0", '*' a small x */
#define LETTERS       0x060479C4u        /* a letter's number in the font, from ' ' on */
#define NIGHTMAREN    0x060469C4u
#define GRADES        0x060469E8u
#define COLOURS       0x06047350u        /* five tables, and the yellow one */
#define YELLOW        0x060473F0u
/* In PLTEX: the letters, and the table's other pieces */
#define LETTER_CELLS  0x0029259Cu
#define PIECE_CELLS   0x0028E334u

/* Pieces: {w, h, names} */
#define NUMERALS      0x0604721Cu        /* 1 to 5 */
#define NUMERAL_BYTES 12u
#define START_EXIT    0x06047258u
#define START_AGAIN   0x06047272u

enum { ENTRY_BYTES = 24, FIRST_ROW = 6, ROW_STEP = 3, OWN_ROW = 22, HINT_ROW = 26, HEAD_ROW = 2 };
enum { TEXT = 0x80, DIGITS = 0x82, FIRST_PIECE = 0xE8, WHITE_TEXT = 0x8000, YELLOW_TEXT = 0xC000 };
enum { NAMES_BASE = 0x80E8, MARE_X = 6, MARE_STEP = 9 };

static const uint32_t mare_heads[SCORE_MARES] = { 0x06047296u, 0x060472B2u, 0x060472CEu, 0x060472EAu };

bool scores_reset(struct score_table *t, const struct gmem *mem)
{
    memset(t, 0, sizeof *t);
    const uint8_t *from = gmem_at(mem, FIRST_SCORES, SCORE_PLACES * ENTRY_BYTES);
    if (!from)
        return false;
    for (unsigned i = 0; i < SCORE_PLACES; i++, from += ENTRY_BYTES) {
        struct score_entry e = { .who = from[0], .boss = (int8_t)from[1], .times = from[2], .link = from[3],
                                 .total = be32(from + 4) };
        for (unsigned m = 0; m < SCORE_MARES; m++)
            e.mare[m] = be32(from + 8 + 4 * m);
        for (unsigned d = 0; d < SCORE_DREAMS; d++)
            t->best[d][i] = e;
    }
    return true;
}

/* func_06046F30 */
int scores_add(struct score_table *t, unsigned dream, const struct score_entry *e)
{
    struct score_entry *best = t->best[dream % SCORE_DREAMS];
    for (int i = 0; i < SCORE_PLACES; i++) {
        if (e->total <= best[i].total)
            continue;
        memmove(&best[i + 1], &best[i], (size_t)(SCORE_PLACES - 1 - i) * sizeof *best);
        best[i] = *e;
        return i;
    }
    return -1;
}

unsigned score_grade(const struct gmem *mem, unsigned dream, unsigned column, uint32_t points)
{
    enum { WHOLE = 5 };
    const uint8_t *limits = gmem_at(mem, GRADE_LIMITS + 4 * dream, 4), *parts = gmem_at(mem, GRADE_PARTS, 24);
    const uint8_t *limit = limits ? gmem_at(mem, be32(limits) + 4 * (column < SCORE_MARES ? column : WHOLE), 4) : NULL;
    unsigned grade = 0;
    while (limit && parts && grade < SCORE_GRADES - 1 &&
           (int32_t)points < math_fxmul((int32_t)be32(parts + 4 * grade), (int32_t)be32(limit)))
        grade++;
    return grade;
}

struct writer {
    uint16_t (*map)[SCORE_MAP_W];
    const struct gmem *mem;
    const struct score_view *v;
};

static void put(const struct writer *w, unsigned x, unsigned y, unsigned name)
{
    if (x < SCORE_MAP_W && y < SCORE_ROWS)
        w->map[y][x] = (uint16_t)name;
}

/* vdp2_put_tilemap_rect */
static void put_piece(const struct writer *w, unsigned x, unsigned y, uint32_t piece)
{
    const uint8_t *p = gmem_at(w->mem, piece, 4);
    unsigned pw = p ? be16(p) : 0, ph = p ? be16(p + 2) : 0;
    if (!pw || !gmem_at(w->mem, piece, 4 + 2 * pw * ph))
        return;
    for (unsigned i = 0; i < pw * ph; i++)
        put(w, x + i % pw, y + i / pw, be16(p + 4 + 2 * i) + NAMES_BASE);
}

static void put_listed(const struct writer *w, unsigned x, unsigned y, uint32_t list, unsigned i)
{
    const uint8_t *p = gmem_at(w->mem, list + 4 * i, 4);
    if (p)
        put_piece(w, x, y, be32(p));
}

/* txt_print_big_vdp2, func_0604791C */
static void put_text(const struct writer *w, unsigned x, unsigned y, const char *s, unsigned n, unsigned colour)
{
    const uint8_t *letters = gmem_at(w->mem, LETTERS, 0x40);
    for (unsigned i = 0; letters && i < n && s[i] >= ' ' && s[i] < 0x60; i++) {
        unsigned cell = colour + TEXT + 2u * letters[s[i] - ' '];
        put(w, x + i, y, cell);
        put(w, x + i, y + 1, cell + 1);
    }
}

/* func_06047A14, func_06047A04: the last digit's place is x + n - 1 */
static void put_number(const struct writer *w, unsigned x, unsigned y, uint32_t value, unsigned n, unsigned colour)
{
    do {
        unsigned cell = colour + DIGITS + 2u * (value % 10);
        n--;
        put(w, x + n, y, cell);
        put(w, x + n, y + 1, cell + 1);
        value /= 10;
    } while (value && n);
}

static void put_total(const struct writer *w, unsigned row, const struct score_entry *e, unsigned colour)
{
    enum { TOTAL_X = 9, GRADE_X = 17, NAME_X = 21, BOSS_X = 31, TIMES_X = 36 };
    enum { DIGITS_SHOWN = 7, BOSSES = 9, NO_MULTIPLIER = 10, MULTIPLIER = 4 };
    put_number(w, TOTAL_X, row, e->total, DIGITS_SHOWN, colour);
    put_listed(w, GRADE_X, row, GRADES, score_grade(w->mem, w->v->dream, SCORE_MARES, e->total));
    const char *name = e->who < SCORE_SLOTS ? w->v->names[e->who]
                     : (const char *)gmem_at(w->mem, GAME_NAMES + SCORE_NAME * (e->who - SCORE_SLOTS), SCORE_NAME);
    if (name)
        put_text(w, NAME_X, row, name, SCORE_NAME, colour);
    if (e->boss >= 0 && e->boss < BOSSES)
        put_listed(w, BOSS_X, row, NIGHTMAREN, (unsigned)e->boss);
    const char *times = e->times < NO_MULTIPLIER ? NULL :
        (const char *)gmem_at(w->mem, MULTIPLIERS + MULTIPLIER * (e->times - NO_MULTIPLIER), MULTIPLIER);
    if (times)
        put_text(w, TIMES_X, row, times, MULTIPLIER, colour);
}

/* func_06046784 */
static void write_totals(const struct writer *w)
{
    const struct score_view *v = w->v;
    for (unsigned i = 0; i < SCORE_PLACES; i++)
        put_total(w, FIRST_ROW + ROW_STEP * i, &v->table->best[v->dream][i],
                  (int)i == v->place ? YELLOW_TEXT : WHITE_TEXT);
    if (v->place < 0)
        put_total(w, OWN_ROW, v->own, YELLOW_TEXT);
}

static void put_mares(const struct writer *w, unsigned row, const struct score_entry *e, unsigned colour)
{
    enum { DIGITS_SHOWN = 6 };
    for (unsigned m = 0; m < SCORE_MARES; m++) {
        unsigned x = MARE_X + MARE_STEP * m;
        put_number(w, x, row, e->mare[m], DIGITS_SHOWN, colour);
        put_listed(w, x + DIGITS_SHOWN, row, GRADES, score_grade(w->mem, w->v->dream, m, e->mare[m]));
    }
}

/* func_06046B74 */
static void write_by_mare(const struct writer *w)
{
    const struct score_view *v = w->v;
    for (unsigned m = 0; m < SCORE_MARES; m++)
        put_piece(w, MARE_X + 1 + MARE_STEP * m, HEAD_ROW, mare_heads[m]);
    for (unsigned i = 0; i < SCORE_PLACES; i++)
        put_mares(w, FIRST_ROW + ROW_STEP * i, &v->table->best[v->dream][i],
                  (int)i == v->place ? YELLOW_TEXT : WHITE_TEXT);
    if (v->place < 0)
        put_mares(w, OWN_ROW, v->own, YELLOW_TEXT);
}

void scores_write(score_map map, const struct gmem *mem, const struct score_view *v, enum score_page page)
{
    const struct writer w = { .map = map, .mem = mem, .v = v };
    memset(map, 0, sizeof(score_map));
    put_piece(&w, 7, HINT_ROW, START_EXIT);
    put_piece(&w, 22, HINT_ROW, START_AGAIN);
    if (page == SCORE_HIDDEN)
        return;
    for (unsigned i = 0; i < SCORE_PLACES; i++)
        put_piece(&w, page == SCORE_TOTALS ? 4 : 2, FIRST_ROW + ROW_STEP * i, NUMERALS + NUMERAL_BYTES * i);
    if (page == SCORE_TOTALS)
        write_totals(&w);
    else
        write_by_mare(&w);
}

const uint8_t *score_cell(const struct gmem *mem, uint16_t name)
{
    unsigned cell = name & 0x3FF;
    if (cell < TEXT)
        return NULL;
    return gmem_at(mem, (cell < FIRST_PIECE ? LETTER_CELLS : PIECE_CELLS) + 32 * cell, 32);
}

const uint8_t *score_colours(const struct gmem *mem, uint16_t name)
{
    enum { FIRST = 8, FIRST_YELLOW = 12, PER_TABLE = 32 };
    unsigned table = name >> 12;
    if (table < FIRST)
        return NULL;
    return gmem_at(mem, table < FIRST_YELLOW ? COLOURS + PER_TABLE * (table - FIRST) : YELLOW, PER_TABLE);
}
