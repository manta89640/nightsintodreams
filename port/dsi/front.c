#include <nds.h>
#include <stdlib.h>
#include <string.h>

#include "common/asset.h"
#include "common/be.h"
#include "common/front_shrink.h"
#include "common/live.h"
#include "common/night_over.h"
#include "common/player_draw.h"
#include "common/save.h"
#include "common/scores.h"
#include "common/select.h"
#include "common/title.h"
#include "frame.h"
#include "front.h"
#include "front_gx.h"
#include "front_view.h"
#include "hud.h"
#include "landtex.h"
#include "platform/platform.h"
#include "view.h"
#include "vdp1_gx.h"

#define PROGRAM_BASE 0x06004000u
#define TITLE_BASE   0x00200000u
#define PLTEX_BASE   0x00280000u
#define TITLE_SEED   0x06045668u         /* D_06045668 */
#define SEL_BASE     0x060C0000u
#define SEL_STAGES   0x060C0844u         /* the stages of the select's eight places */
#define DEMO_ORDER   0x06046160u         /* D_06046160: six stage numbers */

enum { DEMOS = 6, PICTURE_VBLANKS = 2, SPARK_CMDS = 512, MAX_CMDS = SELECT_CMDS };

static uint8_t *program;                 /* 0NIGHTS, kept: every screen has its tables there */
static size_t program_size;
static uint8_t *title_file, *pltex_file, *sel_file, *vdp1, *vdp2;
static struct gmem mem;
static struct title title;
static struct select *sel;
static struct select_files sel_files;
static uint8_t *sel_loaded[3];
static struct select_record record = { .name = "NIGHTS  " };   /* until a save is read */
static struct score_table scores;
static const char names[SCORE_SLOTS][SCORE_NAME] = { { 'N', 'I', 'G', 'H', 'T', 'S', ' ', ' ' } };
static struct night_over over;
static uint8_t *over_file;
static uint32_t seed;
static unsigned demo;
static struct vdp1_cmd cmds[MAX_CMDS];
static uint32_t shown_at;                /* the vblank the last picture was due at */

#define SAVE_FILE "save.bin"
static uint8_t saved[SAVE_BYTES];        /* what the card has */

static void read_save(void)
{
    static uint8_t in[SAVE_BYTES + 1];   /* one more, to see a longer file */
    long n = plat_save_read(SAVE_FILE, in, sizeof in);
    if (n >= 0 && save_unpack(in, (size_t)n, &record, &scores))
        memcpy(saved, in, sizeof saved);
    else
        plat_log(n < 0 ? "No save yet\n" : "The save is damaged: starting a new one\n");
}

void front_save(void)
{
    static uint8_t now[SAVE_BYTES];
    save_pack(now, &record, &scores);
    if (memcmp(now, saved, sizeof now) == 0)
        return;
    if (plat_save_write(SAVE_FILE, now, sizeof now))
        memcpy(saved, now, sizeof saved);
    else
        plat_log("Not saved: no card, or it is full\n");
}

static bool load_program(void)
{
    if (program)
        return true;
    program = asset_load("0NIGHTS", &program_size);
    if (!program)
        return false;
    seed = be32(program + (TITLE_SEED - PROGRAM_BASE));
    demo = DEMOS - 1;
    struct gmem own = { .n = 0 };
    gmem_add(&own, PROGRAM_BASE, program, (uint32_t)program_size);
    if (!scores_reset(&scores, &own))
        return false;
    read_save();
    return true;
}

static void add_file(uint8_t **file, const char *name, uint32_t base)
{
    size_t size = 0;
    *file = asset_load(name, &size);
    gmem_add(&mem, base, *file, (uint32_t)size);
}

/* The back screen's gradient: a colour a line, so a dot number a line. */
static void draw_behind(void)
{
    for (unsigned y = 0; y < SHRINK_H; y++) {
        uint8_t dots[SHRINK_W];
        front_view_colour((uint8_t)(y + 1), front_bg_back(&title.bg, y * SHRINK_LINES / SHRINK_H));
        memset(dots, (int)y + 1, sizeof dots);
        front_view_behind(y, dots);
    }
}

bool front_title_open(void)
{
    vdp1_gx_wait();
    front_view_open();
    hud_open(NULL);
    memset(&mem, 0, sizeof mem);
    if (!load_program())
        return false;
    gmem_add(&mem, PROGRAM_BASE, program, (uint32_t)program_size);
    add_file(&title_file, "TITLE.PRS", TITLE_BASE);
    add_file(&pltex_file, "PLTEX.PRS", PLTEX_BASE);
    vdp1 = calloc(1, 0x80000);
    vdp2 = malloc(FRONT_VRAM_SIZE);
    if (!title_file || !pltex_file || !vdp1 || !vdp2 || !title_start(&title, &mem, vdp2, vdp1, &seed)) {
        plat_log("Title: incomplete load\n");
        front_title_close();
        return false;
    }
    front_gx_open(vdp1, title.bg.cram);
    for (unsigned i = 0; i < TITLE_TEXTURES; i++) {
        uint16_t srca, size;
        if (title_texture(&title, i, &srca, &size))
            front_gx_texture(srca, size, 0x0888);
    }
    front_gx_close();
    draw_behind();
    front_shrink(title_line, &title, TITLE_W, 0, 0, SHRINK_W, SHRINK_H, front_view_picture());
    shown_at = frame_vblanks();
    return true;
}

void front_title_close(void)
{
    front_view_close();
    free(title_file);
    free(pltex_file);
    free(vdp1);
    free(vdp2);
    title_file = pltex_file = vdp1 = vdp2 = NULL;
}

/* Waits until the last picture has had its two vblanks, collecting the buttons newly
 * pressed. False if the console is being turned off. */
static bool wait_turn(uint32_t *pressed)
{
    *pressed = 0;
    do {
        if (!plat_frame_end())
            return false;
        *pressed |= plat_pad_pressed();
    } while (frame_vblanks() - shown_at < PICTURE_VBLANKS);
    shown_at = frame_vblanks();
    return true;
}

enum front_next front_title_frame(void)
{
    uint32_t pressed;
    if (!wait_turn(&pressed))
        return FRONT_OFF;
    front_view_light(title.fade.shown);
    for (unsigned i = 0; i < title.n_changes; i++) {
        const struct title_change *c = &title.changes[i];
        struct shrink_rect r = front_shrink_rect(TITLE_W, c->x, c->y, c->w, c->h);
        front_shrink(title_line, &title, TITLE_W, r.x0, r.y0, r.x1, r.y1, front_view_picture());
    }
    title.n_changes = 0;
    title_tick(&title, 0, false);
    title_tick(&title, front_pad(pressed), true);
    front_gx_draw(cmds, title_draw(&title, cmds, SPARK_CMDS));
    if (title.state != TITLE_DONE)
        return FRONT_STAYS;
    return title.demo_in <= 0 ? FRONT_TO_DEMO : FRONT_TO_SELECT;
}

/* The dream with one of the game's stage numbers, or LANDTEX_STAGES if it isn't ported. */
static unsigned land_of(unsigned stage)
{
    unsigned land = 0;
    while (land < LANDTEX_STAGES && landtex_vdp2_stage(land) != stage)
        land++;
    return land;
}

unsigned front_next_demo(void)
{
    if (!load_program())
        return 0;
    const uint8_t *order = program + (DEMO_ORDER - PROGRAM_BASE);
    for (unsigned tries = 0; tries < DEMOS; tries++) {
        demo = (demo + 1) % DEMOS;
        if (land_of(order[demo]) < LANDTEX_STAGES)
            return land_of(order[demo]);
    }
    return 0;
}

static const uint8_t *load_apart(unsigned i, const char *name, uint32_t *size)
{
    size_t n = 0;
    sel_loaded[i] = asset_load(name, &n);
    *size = (uint32_t)n;
    return sel_loaded[i];
}

/* The two hints under the arc, "dream data" and "select diary", are for screens still to come. */
static bool is_hint(uint16_t srca)
{
    enum { DREAM_DATA = 29, DIARY = 30 };
    uint16_t at, size;
    return (select_texture(sel, DREAM_DATA, &at, &size) && at == srca) ||
           (select_texture(sel, DIARY, &at, &size) && at == srca);
}

static bool textures_lost;

static void use_model_texture(void *user, unsigned id)
{
    (void)user;
    const struct tex_entry *e = &sel->tex.model[id - 1];
    if (id <= sel->tex.n_model && !front_gx_texture(e->srca, e->size, 0x0888))
        textures_lost = true;
}

static bool upload_select(void)
{
    enum { COLOURS_256 = 0x08A0, COLOURS_16 = 0x0880, CHILDREN = 2 };
    textures_lost = false;
    front_gx_open(vdp1, sel->bg.cram);
    for (unsigned i = 0; i < SELECT_TEXTURES; i++) {
        uint16_t srca, size;
        if (select_texture(sel, i, &srca, &size) && !is_hint(srca) &&
            !front_gx_texture(srca, size, i < SELECT_FULL_COLOUR ? COLOURS_256 : COLOURS_16))
            textures_lost = true;
    }
    for (unsigned k = 1; k <= CHILDREN; k++)
        player_form_textures(&mem, k, use_model_texture, NULL);
    model_textures(&mem, SELECT_BADGE_MODEL, use_model_texture, NULL);
    front_gx_close();
    return !textures_lost;
}

/* The clouds, every dot the nearest of the Saturn's. */
static void draw_clouds(void)
{
    enum { CLOUDS = 0 };                 /* NBG0 */
    for (unsigned y = 0; y < SHRINK_H; y++) {
        uint8_t line[SELECT_W], dots[SHRINK_W];
        front_bg_dots(&sel->bg, CLOUDS, 0, y * SHRINK_LINES / SHRINK_H, SELECT_W, line);
        for (unsigned x = 0; x < SHRINK_W; x++)
            dots[x] = line[x * SELECT_W / SHRINK_W];
        front_view_behind(y, dots);
    }
}

static void show_select_changes(void)
{
    enum { FIRST = 0x100, COUNT = 0x500, CLOUDS = 0x700 };
    enum { WORDS_X = 136, WORDS_Y = 160, WORDS_W = 88, WORDS_H = 32 };   /* the score and the name */
    if (sel->colours_changed) {
        front_gx_colours(sel->bg.cram, FIRST, COUNT);
        for (unsigned i = 1; i < 256; i++)
            front_view_colour((uint8_t)i, be16(sel->bg.cram + 2 * (CLOUDS + i)));
        sel->colours_changed = false;
    }
    if (sel->words_changed) {
        struct shrink_rect r = front_shrink_rect(SELECT_W, WORDS_X, WORDS_Y, WORDS_W, WORDS_H);
        front_shrink(select_line, sel, SELECT_W, r.x0, r.y0, r.x1, r.y1, front_view_picture());
        sel->words_changed = false;
    }
}

/* Two ticks and their commands, without the hints. Returns how many had no texture. */
static unsigned step_select(uint16_t held, uint16_t pressed)
{
    static uint16_t before;
    select_tick(sel, before, 0, false);
    select_tick(sel, held, pressed, true);
    before = held;
    unsigned all = select_draw(sel, cmds, MAX_CMDS), n = 0;
    for (unsigned i = 0; i < all; i++)
        if (!is_hint(cmds[i].srca) || (cmds[i].ctrl & 15))
            cmds[n++] = cmds[i];
    return front_gx_draw(cmds, n);
}

bool front_select_open(void)
{
    vdp1_gx_wait();
    front_view_open();
    hud_open(NULL);
    memset(&mem, 0, sizeof mem);
    if (!load_program())
        return false;
    gmem_add(&mem, PROGRAM_BASE, program, (uint32_t)program_size);
    add_file(&sel_file, "SEL.PRS", SEL_BASE);
    add_file(&pltex_file, "PLTEX.PRS", PLTEX_BASE);
    sel_files.mem = &mem;
    sel_files.plmot = load_apart(0, "PLMOT.PRS", &sel_files.plmot_size);
    sel_files.backdrop = load_apart(1, "SELECT_S.PRS", &sel_files.backdrop_size);
    sel_files.pictures = load_apart(2, "SELECT.PRS", &sel_files.pictures_size);
    vdp1 = calloc(1, 0x80000);
    vdp2 = malloc(FRONT_VRAM_SIZE);
    sel = malloc(sizeof *sel);
    const uint8_t *stages = gmem_at(&mem, SEL_STAGES, SELECT_PLACES);
    uint8_t open = 0;
    for (unsigned i = 0; stages && i < SELECT_PLACES; i++)
        open |= (uint8_t)((land_of(stages[i]) < LANDTEX_STAGES) << i);
    if (!stages || !pltex_file || !sel_files.plmot || !sel_files.backdrop || !sel_files.pictures || !vdp1 || !vdp2 ||
        !sel || !select_start(sel, &sel_files, vdp2, vdp1, open, &record) || !upload_select()) {
        plat_log("Dream select: incomplete load\n");
        front_select_close();
        return false;
    }
    draw_clouds();
    show_select_changes();
    shown_at = frame_vblanks();
    return true;
}

void front_select_close(void)
{
    front_view_close();
    for (unsigned i = 0; i < sizeof sel_loaded / sizeof sel_loaded[0]; i++) {
        free(sel_loaded[i]);
        sel_loaded[i] = NULL;
    }
    free(sel);
    free(sel_file);
    free(pltex_file);
    free(vdp1);
    free(vdp2);
    sel = NULL;
    sel_file = pltex_file = vdp1 = vdp2 = NULL;
}

enum select_next front_select_frame(unsigned *land)
{
    uint32_t pressed;
    if (!wait_turn(&pressed))
        return SELECT_OFF;
    front_view_light(sel->fade.shown);
    show_select_changes();
    step_select(front_pad(plat_pad_held()), front_pad(pressed));
    if (sel->state != SELECT_DONE)
        return SELECT_STAYS;
    if (sel->stage < 0)
        return SELECT_TO_THE_TITLE;
    *land = land_of((unsigned)sel->stage);
    return SELECT_TO_DREAM;
}

enum { WORDS_SIZE = 0x1A44, WORDS_PMOD = 0x0880 };

bool front_over_open(void)
{
    enum { SKY = 0, SKY_COLOURS = 0x800, WHITE = 0x7FFF };
    vdp1_gx_wait();
    front_view_open();
    front_view_light(256);
    hud_open(NULL);
    memset(&mem, 0, sizeof mem);
    if (!load_program())
        return false;
    gmem_add(&mem, PROGRAM_BASE, program, (uint32_t)program_size);
    add_file(&over_file, "OVER.PRS", TITLE_BASE);
    vdp1 = calloc(1, 0x80000);
    vdp2 = malloc(FRONT_VRAM_SIZE);
    if (!over_file || !vdp1 || !vdp2 || !night_over_start(&over, &mem, vdp2, vdp1)) {
        plat_log("Night over: incomplete load\n");
        front_over_close();
        return false;
    }
    front_gx_open(vdp1, over.bg.cram);
    front_gx_texture(NIGHT_OVER_SRCA, WORDS_SIZE, WORDS_PMOD);
    front_gx_close();
    for (unsigned i = 0; i < 256; i++)
        front_view_colour((uint8_t)i, i ? be16(over.bg.cram + SKY_COLOURS + 2 * i) : WHITE);
    for (unsigned y = 0; y < SHRINK_H; y++) {
        uint8_t line[SELECT_W], dots[SHRINK_W];
        front_bg_dots(&over.bg, SKY, 0, y * SHRINK_LINES / SHRINK_H, SELECT_W, line);
        for (unsigned x = 0; x < SHRINK_W; x++)
            dots[x] = line[x * SELECT_W / SHRINK_W];
        front_view_behind(y, dots);
    }
    return true;
}

void front_over_close(void)
{
    front_view_close();
    free(over_file);
    free(vdp1);
    free(vdp2);
    over_file = vdp1 = vdp2 = NULL;
}

bool front_over_frame(void)
{
    if (!plat_frame_end())
        return false;
    front_view_light(over.fade.shown);
    night_over_tick(&over, front_pad(plat_pad_pressed()));
    front_gx_draw(cmds, night_over_draw(&over, cmds));
    return !over.done;
}

void front_add_result(const struct dream_result *r, struct score_view *v)
{
    static struct score_entry own;
    unsigned dream = r->stage / 2u % SCORE_DREAMS;
    own = (struct score_entry){ .boss = -1, .total = r->total };     /* the bosses aren't played yet */
    memcpy(own.mare, r->mare_points, sizeof own.mare);
    if (r->total > record.best[dream])
        record.best[dream] = r->total;
    *v = (struct score_view){ .table = &scores, .own = &own, .dream = dream,
                              .place = scores_add(&scores, dream, &own), .names = names };
}

/* Claris' first dream, then a step to the left, which is Elliot's. */
static bool check_select(void)
{
    enum { PICTURES = 110, STEP_AT = 60 };
    uint64_t start = plat_time_us();
    if (!front_select_open())
        return false;
    uint32_t opened = (uint32_t)(plat_time_us() - start), most = 0, most_shown = 0;
    for (unsigned i = 0; i < PICTURES; i++) {
        uint64_t before = plat_time_us();
        uint16_t pad = i == STEP_AT ? FRONT_LEFT : 0;
        unsigned missing = step_select(pad, pad);
        uint32_t us = (uint32_t)(plat_time_us() - before);
        most = us > most ? us : most;
        if (missing) {
            plat_log("Select: %u without texture\n", missing);
            return false;
        }
        plat_frame_end();
        before = plat_time_us();
        front_view_light(sel->fade.shown);
        show_select_changes();
        us = (uint32_t)(plat_time_us() - before);
        most_shown = us > most_shown ? us : most_shown;
        if (i == STEP_AT - 2 || i == PICTURES - 1)
            plat_capture_screen(i == PICTURES - 1 ? "select_elliot" : "select_claris");
    }
    plat_log("Select: open %lu ms, a picture %lu us at\nmost and %lu us to show\n", (unsigned long)(opened / 1000),
             (unsigned long)most, (unsigned long)most_shown);
    front_select_close();
    return true;
}

static bool check_over(void)
{
    enum { LOOK_AT = 200, MOST = 450 };
    if (!front_over_open())
        return false;
    unsigned n = 0;
    while (front_over_frame() && n < MOST)
        if (++n == LOOK_AT)
            plat_capture_screen("night_over");
    front_over_close();
    plat_log("Night over: %u pictures\n", n);
    return n < MOST && n > LOOK_AT;
}

/* Without a card there is nothing to check: the ROM runs all the same. */
static bool check_card(void)
{
    static uint8_t out[SAVE_BYTES], in[SAVE_BYTES + 1];
    for (unsigned i = 0; i < sizeof out; i++)
        out[i] = (uint8_t)(i * 7 + (i >> 8));
    uint64_t start = plat_time_us();
    if (!plat_save_write("check.bin", out, sizeof out)) {
        plat_log("Card: none to write to\n");
        return true;
    }
    uint32_t us = (uint32_t)(plat_time_us() - start);
    long n = plat_save_read("check.bin", in, sizeof in);
    bool same = n == (long)sizeof out && memcmp(in, out, sizeof out) == 0;
    plat_log("Card: written in %lu ms, %s\n", (unsigned long)(us / 1000), same ? "read back" : "WRONG");
    return same;
}

bool front_check(void)
{
    enum { LATE = 140 };
    if (!front_title_open())
        return false;
    uint32_t most = 0;
    for (unsigned i = 0; i < LATE; i++) {
        uint64_t before = plat_time_us();
        title_tick(&title, 0, false);
        title_tick(&title, 0, true);
        unsigned n = title_draw(&title, cmds, SPARK_CMDS), missing = front_gx_draw(cmds, n);
        uint32_t us = (uint32_t)(plat_time_us() - before);
        most = us > most ? us : most;
        if (missing) {
            plat_log("Title: %u of %u without texture\n", missing, n);
            return false;
        }
        plat_frame_end();
        front_view_light(title.fade.shown);
        if (i == 15 || i == LATE - 1)
            plat_capture_screen(i == 15 ? "title_fade" : "title");
    }
    uint64_t before = plat_time_us();
    front_shrink(title_line, &title, TITLE_W, 0, 0, SHRINK_W, SHRINK_H, front_view_picture());
    plat_log("Title: a picture %lu us at most,\nthe whole screen %lu us\n", (unsigned long)most,
             (unsigned long)(plat_time_us() - before));
    front_title_close();
    return check_select() && check_over() && check_card();
}
