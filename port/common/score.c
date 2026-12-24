/* Points, links and the numbers that show them (asm/game/0601A27C.s). */
#include "stage_internal.h"

#include <string.h>

#include "be.h"
#include "sfx.h"
#include "sprite.h"

#define LINK_TICKS 64

/* A popup's sprite sets: the words, and the digits, whose parts are written
 * into the 16 buffers after D_0601A764's table of offsets. */
#define WORDS_GFX       0x0601440Eu
#define DIGIT_PARTS     0x06014576u   /* by digit; the 11th is the multiplication sign */
#define PART_SIZE       20
#define POPUPS          16
#define NEVER_MOVE      0x7FFFFFFF

static uint8_t *popup_text(struct stage_play *sp, unsigned popup)
{
    return sp->score.popup_text + be16(sp->score.popup_text + 2 * popup);
}

/* One digit's part, x units right of where its sprite set has it. */
static uint8_t *put_part(const struct stage_play *sp, uint8_t *out, unsigned digit, int x)
{
    const uint8_t *table = stage_mem(sp, DIGIT_PARTS, 11 * 2);
    const uint8_t *part = table ? stage_mem(sp, DIGIT_PARTS + be16(table + 2 * digit), 10) : NULL;
    if (!part)
        return out;
    memcpy(out, part, 10);
    unsigned at = (uint16_t)(be16(part + 2) + x);
    out[2] = (uint8_t)(at >> 8);
    out[3] = (uint8_t)at;
    return out + PART_SIZE;
}

/* "<points>" or "<points>x<mult>", from the right. */
static void write_popup(struct stage_play *sp, unsigned popup, unsigned points, int mult)
{
    int digits = 0;
    for (unsigned v = points; digits == 0 || v; v /= 10)
        digits++;
    int x = 4 * (digits - 1);
    uint8_t *out = popup_text(sp, popup);
    if (mult != 1) {
        x += 8;
        out = put_part(sp, out, (unsigned)mult & 15, x);
        out = put_part(sp, out, 10, x - 8);
        x -= 16;
    }
    for (int n = 0; n < 5 && (n == 0 || points); n++, points /= 10, x -= 8)
        out = put_part(sp, out, points % 10, x);
    out[0] = out[1] = 0xFF;
}

/* A popup's fields: work0+4 ticks left, work0+6 ticks until it starts. */
#define POPUP_LIFE  4
#define POPUP_DELAY 6

/* func_0601A6D8 */
static void popup_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    struct obj_body *b = &obj->b;
    int delay = w0_s16(obj, POPUP_DELAY) - 1;
    if (delay > 0) {
        w0_set16(obj, POPUP_DELAY, (int16_t)delay);
        return;
    }
    int life = w0_s16(obj, POPUP_LIFE) - 1;
    if (life <= 0) {
        obj_free(sys, obj);
        return;
    }
    w0_set16(obj, POPUP_LIFE, (int16_t)life);
    b->rot_x += 4;      /* the game's limit of 0xF0 comes after it is stored */
    if (b->vx != NEVER_MOVE) {
        b->x = (int32_t)((uint32_t)b->x + (uint32_t)b->vx);
        b->y = (int32_t)((uint32_t)b->y + (uint32_t)b->vy);
    }
    if (!stage_drawing(sp))
        return;
    const uint8_t *frames = stage_sprite_frame(sp, b->gfx, (uint16_t)b->frame, NULL);
    if (!frames)
        return;
    struct sprite_ctx ctx = {
        .mctx = sp->draw->ctx, .tex_table = sp->tex.sprite, .tex_count = sp->tex.n_sprite,
    };
    struct sprite_obj spr = {
        .colr_or_pal = b->color, .frame = (uint16_t)b->frame, .scale_x = b->rot_x, .frames = frames,
        .x = b->x, .y = b->y, .z = b->z,
    };
    sprite_draw_obj(&ctx, sp->draw->zl, &spr, 0x100);
}

struct popup_look {
    int32_t y;
    int16_t life;
    int8_t word;        /* the words' frame; the next one is for a multiplied score */
    int still;
};

static void spawn_popup(struct stage_play *sp, const struct popup_look *look, int points, int mult)
{
    struct score_state *sc = &sp->score;
    unsigned popup = sc->popup;
    struct obj_node *part[2];       /* the words, then the digits before them */
    for (int i = 0; i < 2; i++) {
        struct obj_node *n = part[i] = stage_spawn(sp, OBJ_LIST_STAGE, popup_handler, 0x0601A6D8u);
        if (!n)
            continue;
        n->b.x = 0xB0 << 16;
        n->b.y = look->y;
        n->b.z = (i ? 16 : 20) << 16;
        w0_set16(n, POPUP_LIFE, look->life);
        w0_set16(n, POPUP_DELAY, sc->popup_delay);
        /* Fans out by turns. The bigger one's speed takes it off the screen one
         * tick and back the next. */
        n->b.vx = look->still ? (int32_t)0x80000001u : (int32_t)((popup & 3) << 16) / 2 - 0xC000;
        n->b.vy = look->still ? (int32_t)0x80000001u : -0x18000;
        int scale = (points >> 5) + 80;
        n->b.rot_x = (int16_t)(scale >= 0x400 ? 0x400 : scale);
    }
    if (part[0]) {
        part[0]->b.gfx = WORDS_GFX;
        part[0]->b.color = 0x10;
        part[0]->b.frame = (int16_t)(look->word + (mult != 1));
    }
    if (part[1]) {
        part[1]->b.gfx = POPUP_TEXT_ADDR;
        part[1]->b.frame = (int16_t)popup;
    }
    write_popup(sp, popup, (unsigned)points, mult);
    sc->popup_delay = (int8_t)(sc->popup_delay + 16);
    sc->popup = (uint8_t)((popup + 1) % POPUPS);
}

static int award(struct stage_play *sp, int base, int mult)
{
    if (sp->score.bonus_time)
        mult *= 2;
    sp->score.points += (uint32_t)((uint16_t)base * (uint16_t)mult);
    return mult;
}

void score_add(struct stage_play *sp, int base, int mult)
{
    static const struct popup_look look = { 0x70 << 16, 0x3C, 0, 0 };
    spawn_popup(sp, &look, base, award(sp, base, mult));
}

void score_bonus(struct stage_play *sp, int base, int mult)
{
    static const struct popup_look look = { 0x9E << 16, 0x5A, 2, 1 };
    /* Also notes that one of 300 points or more came (D_0604DBB4). */
    spawn_popup(sp, &look, base, award(sp, base, mult));
}

void score_link(struct stage_play *sp, int base, int mult)
{
    static const uint8_t times[11] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 10 };      /* D_0601A260 */
    static const uint8_t higher[10] = { 0, 4, 2, 7, 4, 11, 7, 14, 11, 19 };     /* D_0601A270 */
    static const uint8_t pan[2] = { 0x20, 0x60 };                               /* D_0601A27A */
    struct score_state *sc = &sp->score;
    if (sc->link_time > 0)
        base *= times[sc->links < 10 ? sc->links : 10];
    else
        sc->links = 0;
    sfx_transpose(5, higher[sc->links < 9 ? sc->links : 9]);
    sfx_pan(5, pan[sc->links & 1]);
    sc->links++;
    sc->link_time = LINK_TICKS;
    score_add(sp, base, mult);
}

void score_link_only(struct stage_play *sp)
{
    struct score_state *sc = &sp->score;
    if (sc->link_time <= 0)
        sc->links = 0;
    sc->links++;
    sc->link_time = LINK_TICKS;
}

void score_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play *sp = user;
    struct score_state *sc = &sp->score;
    if (sc->link_time > 0)
        sc->link_time--;
    else
        sc->links = 0;
    if (sc->popup_delay > 0)
        sc->popup_delay--;
}

/* After the stage's objects: they see it from the next tick. */
static void bonus_time_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    struct stage_play *sp = user;
    sp->score.bonus_time = 1;
    obj_free(sys, obj);
}

/* The dream's settings (GBR+28, 0x2A0) leave the other events of this table
 * (D_0601B78C) out: points for the chips given, and the messages. */
void mare_events_handler(struct obj_sys *sys, struct obj_node *obj, void *user)
{
    (void)sys;
    (void)obj;
    struct stage_play *sp = user;
    struct score_state *sc = &sp->score;
    if (sc->event & MARE_CAPTURE_BROKEN) {
        int left = 120 - (int)(sp->gs.play_time / 60);
        sc->points += left > 0 ? 100u * (unsigned)left : 0;     /* func_0601B870 */
        stage_spawn(sp, OBJ_LIST_EFFECT, bonus_time_handler, 0x0601BA80u);
    }
    if (sc->event & MARE_DONE)
        sp->chips_held = 0;     /* 0x0601DE58, after counting them */
    sc->event = 0;
}

void score_next_mare(struct stage_play *sp)
{
    struct score_state *sc = &sp->score;
    sc->bonus_time = 0;
    sc->mare_points[sp->mare < 3 ? sp->mare : 3] = sc->points;
    sc->points = 0;
}

uint32_t score_total(const struct stage_play *sp)
{
    uint32_t sum = sp->score.points;
    for (int i = 0; i < 4; i++)
        sum += sp->score.mare_points[i];
    return sum;
}

void score_init(struct stage_play *sp)
{
    struct score_state *sc = &sp->score;
    memset(sc, 0, sizeof *sc);
    const uint8_t *text = stage_mem(sp, POPUP_TEXT_ADDR, POPUP_TEXT_SIZE);
    if (text)
        memcpy(sc->popup_text, text, POPUP_TEXT_SIZE);
}
