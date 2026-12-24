#include "title.h"

#include <string.h>

#include "be.h"
#include "sfx.h"

#define UNIT 65536

/* In 0NIGHTS */
#define REG_TABLE      0x060452B4u       /* D_060452B4 */
#define UPLOADS        0x06045328u       /* D_06045328 */
#define SPARK_TEXTURES 0x0604540Cu       /* D_0604540C: offset / 8 in VDP1 VRAM, CMDSIZE */
/* In TITLE.BIN */
#define PICTURE_NAMES  0x00200004u       /* two pages of 32x32 pattern names, side by side */
#define PAGE_NAMES     0x800u
#define EYES           0x00201004u       /* four pictures of the eyes: w, h, pattern names */
#define EYES_BYTES     0x28u
#define PROMPT_OFF     0x002010A4u
#define PROMPT_ON      0x002010D8u
#define SPARK_KINDS    0x0022CEFCu       /* each kind's frames, then its script, by these offsets: */
#define BACK_LINES     0x0022D264u
#define SPARK_PIXELS   0x0022C81Cu
#define SPARK_COLOURS  0x0022CE1Cu
#define HUD_NAMES      0x00294D1Cu       /* in PLTEX */

#define PICTURE_CHARS  0x1040u           /* added to the picture's pattern names */
#define PICTURE_MAP    0x58000u
#define EYES_AT        0x58124u
#define PROMPT_AT      0x582E0u
#define SPARK_VRAM     0x50000u
#define SPARK_LEVELS   7                 /* seven colours, darker and darker as they fall */

enum { DEMO_AFTER = 900, SELECT_AFTER = 48, DEMO_FADE = 129 };
enum { SPARK_TOP = 70, SPARK_FADES_FROM = 95, SPARK_BOTTOM = 160, SPARK_FALL = UNIT / 2 };

static const struct { uint16_t frames, script; } kinds[2] = { { 0, 0x15C }, { 0x1D2, 0x2FE } };

/* vdp1_build_fog_cluts (0x0600D528) towards black: eight tables from each 16 colours. */
static void build_cluts(uint8_t *to, const uint8_t *from, unsigned tables)
{
    for (unsigned i = 0; i < tables * 16; i++) {
        unsigned colour = be16(from + 2 * i);
        for (unsigned level = 0; level < 8; level++) {
            unsigned out = 0x8000;
            for (unsigned shift = 0; shift < 15; shift += 5) {
                int32_t c = colour >> shift & 31;
                out |= (unsigned)((c * UNIT - c * UNIT / 8 * (int32_t)level) >> 16) << shift;
            }
            store_be16(to + (i / 16 * 8 + level) * 32 + i % 16 * 2, (uint16_t)out);
        }
    }
}

/* func_06045848: a w x h piece of the picture's map. */
static void put_piece(struct title *t, uint32_t piece, uint32_t at)
{
    const uint8_t *p = gmem_at(t->mem, piece, 4);
    unsigned w = p ? be16(p) : 0, h = p ? be16(p + 2) : 0;
    if (!w || !gmem_at(t->mem, piece, 4 + 2 * w * h))
        return;
    for (unsigned y = 0; y < h; y++)
        for (unsigned x = 0; x < w; x++)
            store_be16(t->bg.vram + at + y * 64 + x * 2, (uint16_t)(be16(p + 4 + 2 * (y * w + x)) + PICTURE_CHARS));
    unsigned cell = (at - PICTURE_MAP) / 2;
    struct title_change c = { (uint16_t)(cell % 32 * 16 + cell / 1024 * 512), (uint16_t)(cell % 1024 / 32 * 16),
                              (uint16_t)(w * 16), (uint16_t)(h * 16) };
    for (unsigned i = 0; i < t->n_changes; i++)
        if (t->changes[i].x == c.x && t->changes[i].y == c.y)
            return;
    if (t->n_changes < sizeof t->changes / sizeof t->changes[0])
        t->changes[t->n_changes++] = c;
}

bool title_texture(const struct title *t, unsigned i, uint16_t *srca, uint16_t *size)
{
    const uint8_t *e = i < TITLE_TEXTURES ? gmem_at(t->mem, SPARK_TEXTURES + 4 * i, 4) : NULL;
    if (!e)
        return false;
    *srca = (uint16_t)(SPARK_VRAM / 8 + be16(e));
    *size = be16(e + 2);
    return true;
}

/* func_06045460: the picture's map, the sky behind it, the sparks' textures. */
static bool build_picture(struct title *t)
{
    const uint8_t *names = gmem_at(t->mem, PICTURE_NAMES, 2 * PAGE_NAMES);
    const uint8_t *lines = gmem_at(t->mem, BACK_LINES, 60 * 2);
    const uint8_t *hud = gmem_at(t->mem, HUD_NAMES, PAGE_NAMES);
    const uint8_t *colours = gmem_at(t->mem, SPARK_COLOURS, SPARK_LEVELS * 32);
    if (!names || !lines || !hud || !colours)
        return false;
    front_bg_fill_page(&t->bg, 0x5D800, hud, 0x2294, 32, 32);
    front_bg_fill_page(&t->bg, PICTURE_MAP, names, PICTURE_CHARS, 32, 32);
    front_bg_fill_page(&t->bg, PICTURE_MAP + PAGE_NAMES, names + PAGE_NAMES, PICTURE_CHARS, 32, 32);
    front_bg_set(&t->bg, VDP2_BKTA, 0x92F2);
    front_bg_set(&t->bg, VDP2_BKTA + 2, 0xF100);
    for (unsigned i = 0; i < 60; i++)
        memcpy(t->bg.vram + 0x5E32E - 2 * (i + 1), lines + 2 * i, 2);
    front_bg_set(&t->bg, VDP2_CCCTL, 0x0040);
    front_bg_set(&t->bg, VDP2_PRINA, 0x0601);
    t->bg.regs[VDP2_PRINA + 3] = 7;
    t->bg.regs[VDP2_PRISA] = t->bg.regs[VDP2_PRISA + 2] = t->bg.regs[VDP2_PRISA + 3] = 2;
    front_bg_set(&t->bg, VDP2_SPCTL, 0x3023);

    uint32_t from = SPARK_PIXELS;
    for (unsigned i = 0; i < TITLE_TEXTURES; i++) {
        uint16_t srca, size;
        if (!title_texture(t, i, &srca, &size))
            return false;
        uint32_t bytes = (uint32_t)(size >> 8) * (size & 0xFF) * 4;
        const uint8_t *pixels = gmem_at(t->mem, from, bytes);
        if (!pixels)
            return false;
        memcpy(t->vdp1 + srca * 8u, pixels, bytes);
        from += bytes;
    }
    build_cluts(t->vdp1 + TITLE_SPARK_CLUT * 8, colours, SPARK_LEVELS);
    return true;
}

bool title_start(struct title *t, const struct gmem *mem, uint8_t *vdp2_vram, uint8_t *vdp1_vram, uint32_t *seed)
{
    memset(t, 0, sizeof *t);
    t->mem = mem;
    t->bg.vram = vdp2_vram;
    t->vdp1 = vdp1_vram;
    t->seed = seed;
    t->demo_in = DEMO_AFTER;
    memset(vdp2_vram, 0, FRONT_VRAM_SIZE);
    if (!front_bg_regs(&t->bg, mem, REG_TABLE) || !front_bg_upload(&t->bg, mem, UPLOADS) || !build_picture(t))
        return false;
    front_fade_start(&t->fade, -256, 4, 64);
    t->fade.shown = -255;
    return true;
}

/* func_06045864: a new spark on each tick. */
static void add_spark(struct title *t)
{
    uint32_t r = front_random(t->seed);
    if (t->n_sparks == TITLE_SPARKS)
        return;
    struct title_spark *s = &t->sparks[(t->first + t->n_sparks++) % TITLE_SPARKS];
    /* The divider takes the number as positive (the high word is 0). */
    int16_t x = (int16_t)(r % 240 + 60);
    unsigned kind = x & 8 ? 1 : 0;
    *s = (struct title_spark){ .x = x, .y = SPARK_TOP * UNIT, .on = true,
                               .frames = gmem_at(t->mem, SPARK_KINDS + kinds[kind].frames, 2),
                               .script = gmem_at(t->mem, SPARK_KINDS + kinds[kind].script, 4) };
}

/* func_06045780: the eyes, closing and opening once in 32 to 287 ticks, and the
 * words, on and off. */
static void animate(struct title *t)
{
    static const int8_t eyes[13] = { [0] = 0, [2] = 1, [4] = 2, [8] = 3, [10] = 2, [12] = 1,
                                     [1] = -1, [3] = -1, [5] = -1, [6] = -1, [7] = -1, [9] = -1, [11] = -1 };
    if (--t->blink < 0)
        t->blink = (int)(front_random(t->seed) & 0xFF) + 32;
    if (t->blink <= 12 && eyes[t->blink] >= 0)
        put_piece(t, EYES + (unsigned)eyes[t->blink] * EYES_BYTES, EYES_AT);
    if (!(++t->prompt & 63))
        put_piece(t, t->prompt & 64 ? PROMPT_ON : PROMPT_OFF, PROMPT_AT);
    add_spark(t);
}

static void drop_sparks(struct title *t)
{
    unsigned n = t->n_sparks;
    for (unsigned i = 0; i < n; i++) {
        struct title_spark *s = &t->sparks[(t->first + i) % TITLE_SPARKS];
        s->y += SPARK_FALL;
        if (s->y >= SPARK_BOTTOM * UNIT)
            s->on = false;
        else if (s->script)
            front_anim_step(&s->anim, s->script);
    }
    while (t->n_sparks && !t->sparks[t->first].on) {
        t->first = (t->first + 1) % TITLE_SPARKS;
        t->n_sparks--;
    }
}

void title_tick(struct title *t, uint16_t pressed, bool draws)
{
    enum title_state was = t->state;
    if (was == TITLE_DONE)
        return;
    animate(t);
    switch (was) {
    case TITLE_WAITING:
        if (--t->demo_in <= 0) {
            t->state = TITLE_TO_DEMO;
            t->wait = DEMO_FADE;
            front_fade_start(&t->fade, 0, -2, 128);
        } else if (t->fade.shown >= 0 && (pressed & FRONT_START)) {
            t->state = TITLE_TO_SELECT;
            t->wait = SELECT_AFTER + 1;
            sfx_play(7, 1, 0);
        }
        break;
    case TITLE_TO_SELECT:
        /* func_060459A8, a tick after the press: the sparks go and the picture fades. */
        if (t->wait == SELECT_AFTER + 1) {
            t->n_sparks = 0;
            front_fade_start(&t->fade, 0, -8, 32);
        }
        if (--t->wait == 0)
            t->state = TITLE_DONE;
        break;
    default:
        if (--t->wait == 0)
            t->state = TITLE_DONE;
        break;
    }
    if (t->state != TITLE_TO_SELECT || t->wait > SELECT_AFTER)
        drop_sparks(t);
    else
        t->n_sparks = 0;
    front_fade_tick(&t->fade, draws);
}

void title_line(const void *picture, unsigned x, unsigned y, unsigned n, uint16_t *line)
{
    enum { WORDS = 2, CITY = 1 };        /* NBG2, over NBG1; the first is empty here */
    const struct title *t = picture;
    uint16_t over[TITLE_W];
    front_bg_row(&t->bg, CITY, x, y, n, line);
    front_bg_row(&t->bg, WORDS, x, y, n, over);
    for (unsigned i = 0; i < n; i++)
        if (over[i])
            line[i] = over[i];
}

/* func_0604569C: a frame is a list of parts (texture, flips, x, y). */
unsigned title_draw(const struct title *t, struct vdp1_cmd *cmds, unsigned max)
{
    unsigned n = 0;
    for (unsigned i = 0; i < t->n_sparks; i++) {
        const struct title_spark *s = &t->sparks[(t->first + i) % TITLE_SPARKS];
        if (!s->on || !s->frames)
            continue;
        int y = s->y >> 16, darker = (y - SPARK_FADES_FROM) & ~3;
        if (darker < 0) darker = 0;
        if (darker > 28) darker = 28;
        const uint8_t *part = s->frames + be16(s->frames + 2 * s->anim.frame);
        for (; !(be16(part) & 0x8000) && n < max; part += 8) {
            struct vdp1_cmd *c = &cmds[n];
            memset(c, 0, sizeof *c);
            if (!title_texture(t, be16(part), &c->srca, &c->size))
                break;
            c->ctrl = (uint16_t)(0x1000 | be16(part + 2));
            c->pmod = 0x0888;
            c->colr = (uint16_t)(TITLE_SPARK_CLUT + darker);
            c->xa = (int16_t)(be16(part + 4) + s->x);
            c->ya = (int16_t)(be16(part + 6) + y);
            n++;
        }
    }
    return n;
}
