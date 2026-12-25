#include "select.h"

#include <string.h>

#include "be.h"
#include "camera.h"
#include "player_draw.h"
#include "sfx.h"

/* In 0NIGHTS */
#define TITLE_REGS     0x060452B4u       /* the title's registers, which this screen changes */
#define MOTIONS        0x06029ED4u
#define GRADE_LIMITS   0x0601D210u       /* per dream: its six scores, the last for the whole dream */
#define GRADE_PARTS    0x0601D1F8u       /* how much of it each grade takes, 16.16 */
#define BADGE_ANGLES   0x0601D2D8u
#define BADGE_SHADING  0x0601D6E8u
/* In PLTEX: the words' letters, which the title has already loaded for this screen */
#define FONT           0x0029359Cu
#define FONT_COLOURS   0x00291634u
/* In SEL.BIN */
#define STAGES         0x060C0844u       /* the eight places' stage numbers */
#define CHILDREN       0x060C0854u       /* whose they are: 1 Elliot, 2 Claris */
#define TEXT_PLACES    0x060C1107u
#define TEXTURES       0x060C1184u       /* offset / 8 and CMDSIZE */
#define FRAME_SPRITES  0x060C122Cu
#define ELLIOT_NAME    0x060C12FEu
#define CLARIS_NAME    0x060C1310u
#define ICON_PLACES    0x060C1322u
#define BEAMS          0x060C1342u
#define WINDOWS        0x060C1382u
#define STAR_FRAMES    0x060C13C2u
#define STAR_SCRIPTS   0x060C141Cu
#define LETTERS        0x060C2B00u

/* In SELECT_S */
#define CLOUD_CHARS    0x0u
#define WORD_CHARS     0xBA00u
/* In SELECT */
#define CLOUD_COLOURS  0x800u
#define SPRITE_PIXELS  0xA10u
#define WINDOW_COLOURS 0x2124Cu
#define SPRITE_COLOURS 0x2224Cu
#define GLOW_COLOURS   0x22C4Cu

/* Colours by their number in the colour RAM. */
enum { GLOW = 0x100, WINDOW = 0x200, CLOUD = 0x700, BANK = 0x100, SPRITE_BANKS = 0x500, FADING = 0x600 };

#define CLOUD_MAP      0x58000u
#define WORD_MAP       0x5C000u
#define TEXTURE_VRAM   0xA000u           /* / 8 */
#define BADGE_GOURAUD  0x1B20u
#define SHADING_BYTES  0x90u

enum { FIRST_WAIT = 60, ALONE = 0x4650, CHOSEN_FOR = 60, LEAVE_AFTER = 128 };
enum { FIRST_REPEAT = 30, NEXT_REPEAT = 10 };
enum { ELLIOTS = 1, ICON = 28 };
enum { SPRITE_MODE = 0x08A0, STAR_MODE = 0x0880, STAR_COLOURS = 0x46F0 };
enum { ICON_CHOSEN = 0x4100, WINDOW_COLR = 0x4200, ICON_COLR = 0x4300, BEAM_COLR = 0x4400 };
enum { ICON_Z = 0x135, WINDOW_Z = 0x136 };
/* The light on the first child, and on the other, while either is looked at. */
enum { CLARIS_LIT = 0x31, ELLIOT_LIT = 0x32, CHOSEN_LIT = 0x33, CLARIS_DIM = 0x34 };

static const uint8_t *sel(const struct select *s, uint32_t at, uint32_t n)
{
    return gmem_at(s->files.mem, at, n);
}

static void set_colours(struct select *s, unsigned to, uint32_t from, unsigned n)
{
    const uint8_t *p = s->files.pictures + from;
    for (unsigned i = 0; i < n; i++)
        store_be16(s->bg.cram + 2 * (to + i), be16(p + 2 * i) & 0x7FFF);
    s->colours_changed = true;
}

bool select_texture(const struct select *s, unsigned i, uint16_t *srca, uint16_t *size)
{
    const uint8_t *e = i < SELECT_TEXTURES ? sel(s, TEXTURES + 4 * i, 4) : NULL;
    if (!e)
        return false;
    *srca = (uint16_t)(TEXTURE_VRAM + be16(e));
    *size = be16(e + 2);
    return true;
}

/* f_060C0FDC */
static bool load_textures(struct select *s)
{
    uint32_t from = SPRITE_PIXELS;
    for (unsigned i = 0; i < SELECT_TEXTURES; i++) {
        uint16_t srca, size;
        if (!select_texture(s, i, &srca, &size))
            return false;
        uint32_t bytes = (uint32_t)(size >> 8) * (size & 0xFF) * (i < SELECT_FULL_COLOUR ? 8 : 4);
        if (from + bytes > s->files.pictures_size)
            return false;
        memcpy(s->vdp1 + srca * 8u, s->files.pictures + from, bytes);
        from += bytes;
    }
    return true;
}

/* f_060C085C: the clouds are NBG0, 16x16 dots of 256 colours; the words NBG2, 8x8 of 16. */
static void set_registers(struct front_bg *bg)
{
    static const struct { uint8_t reg; uint16_t value; } regs[] = {
        { VDP2_BGON, 0x0005 }, { VDP2_CHCTLA, 0x1111 }, { VDP2_PNCN0, 0x80EC }, { VDP2_PNCN0 + 2, 0x80C4 },
        { VDP2_PNCN0 + 4, 0x800A }, { VDP2_MPOFN, 0x0422 }, { VDP2_MPABN0, 0x3030 }, { VDP2_MPABN0 + 2, 0x3030 },
        { VDP2_MPABN0 + 4, 0x3434 }, { VDP2_MPABN0 + 6, 0x3434 }, { VDP2_MPABN0 + 8, 0x2E2E },
        { VDP2_MPABN0 + 10, 0x2E2E }, { VDP2_CCCTL, 0x0141 }, { VDP2_SPCTL, 0x1223 }, { VDP2_PRINA, 0x0104 },
    };
    for (unsigned i = 0; i < sizeof regs / sizeof regs[0]; i++)
        front_bg_set(bg, regs[i].reg, regs[i].value);
    front_bg_set(bg, VDP2_CHCTLA + 2, 0x0100);
    bg->regs[VDP2_PLSZ + 1] = 0x0C;
    bg->regs[VDP2_PRINA + 3] = 7;
    bg->regs[VDP2_PRISA] = 1;
    bg->regs[VDP2_PRISA + 2] = 3;
    bg->regs[VDP2_PRISA + 3] = 2;
}

/* func_06045A50: the two stand where the title made them, back to back. */
static void place_children(struct select *s)
{
    for (unsigned k = 0; k < 2; k++) {
        struct select_child *c = &s->kids[k];
        struct obj_body *b = &c->obj.b;
        b->work0[6] = k ? 1 : 2;
        b->work0[7] = k ? 0x10 : 0x20;
        b->x = k ? 0x10600000 : 0x10000000;
        b->y = 0x02000000;
        b->z = 0x10000000;
        b->rot_y = k ? 0x6000 : 0;
        b->gfx = 0x10000;
        b->gouraud = k ? 0x190E : 0x1801;
        c->ps.head_height = 34;
        c->ps.anim.motion_req = k ? 0xB1 : 0xC3;
        c->ps.anim.motion_cur = -1;
    }
}

static void add_stars(struct select *s)
{
    uint32_t seed = 0;
    for (unsigned i = 0; i < SELECT_STARS; i++) {
        struct select_star *star = &s->stars[i];
        star->x = (int16_t)(front_random(&seed) % SELECT_W);
        star->y = (int16_t)(front_random(&seed) % SELECT_H);
        const uint8_t *script = sel(s, STAR_SCRIPTS + (star->y & 60), 4);
        star->script = script ? sel(s, be32(script), 8) : NULL;
    }
}

static int next_open(const struct select *s, int place, int step)
{
    for (unsigned i = 0; i < SELECT_PLACES && !(s->open >> place & 1); i++)
        place = (place + step) & (SELECT_PLACES - 1);
    return place;
}

/* func_0601D1C0 */
static int8_t grade_of(const struct select *s, unsigned dream, uint32_t score)
{
    const uint8_t *limits = sel(s, GRADE_LIMITS + 4 * dream, 4), *parts = sel(s, GRADE_PARTS, 24);
    const uint8_t *limit = limits ? sel(s, be32(limits), 24) : NULL;
    int8_t grade = 0;
    while (limit && grade < 5 &&
           (int32_t)score < math_fxmul((int32_t)be32(parts + 4 * grade), (int32_t)be32(limit + 20)))
        grade++;
    return grade;
}

static uint8_t stage_at(const struct select *s, int place)
{
    return *sel(s, STAGES + (unsigned)place, 1);
}

static bool elliots(const struct select *s)
{
    return *sel(s, CHILDREN + (unsigned)s->place, 1) == ELLIOTS;
}

/* f_060C1148: letters are two patterns high. */
static void write_text(struct select *s, unsigned line, unsigned base, const char *text, unsigned n)
{
    const uint8_t *place = sel(s, TEXT_PLACES + 2 * line, 2), *letters = sel(s, LETTERS, 0x60);
    uint8_t *to = s->bg.vram + WORD_MAP + place[1] * 128u + place[0] * 2u;
    for (unsigned i = 0; i < n && text[i]; i++, to += 2) {
        uint16_t name = (uint16_t)(base + letters[(uint8_t)(text[i] - ' ') % 0x60] * 2u);
        if (be16(to) == name && be16(to + 128) == (uint16_t)(name + 1))
            continue;
        store_be16(to, name);
        store_be16(to + 128, (uint16_t)(name + 1));
        s->words_changed = true;
    }
}

enum { TEXT_YELLOW = 0x9080, TEXT_WHITE = 0x8080, DIGITS = 7 };

/* f_060C105C */
static void write_record(struct select *s)
{
    char digits[DIGITS];
    uint32_t score = s->record->best[stage_at(s, s->place) >> 1];
    for (unsigned i = DIGITS; i-- > 0; score /= 10)
        digits[i] = score || i == DIGITS - 1 ? (char)('0' + score % 10) : ' ';
    write_text(s, 0, TEXT_YELLOW, "<         <", 11);
    write_text(s, 1, TEXT_WHITE, digits, DIGITS);
    write_text(s, 2, TEXT_WHITE, s->record->name, 8);
}

/* f_060C0000: a direction held down counts as pressed again every few ticks. */
static void read_pad(struct select *s, uint16_t held, uint16_t pressed)
{
    unsigned now = held & FRONT_DIRECTIONS, before = s->held & FRONT_DIRECTIONS;
    s->held = held;
    s->pressed = pressed;
    if (now != before) {
        s->repeat_in = FIRST_REPEAT;
    } else if (--s->repeat_in <= 0) {
        s->pressed |= (uint16_t)now;
        s->repeat_in = NEXT_REPEAT;
    }
}

/* f_060C06C8 */
static void choose(struct select *s)
{
    if (s->wait <= 0) {
        if (!s->pressed)
            return;
        if (s->state == SELECT_CHOOSING && s->pressed & (FRONT_A | FRONT_C | FRONT_START)) {
            s->state = SELECT_CHOSEN;
            s->stage = stage_at(s, s->place);
            write_text(s, 0, TEXT_YELLOW, "           ", 11);
            write_text(s, 2, TEXT_YELLOW, "        ", 8);
            s->grade = -1;
            s->wait = CHOSEN_FOR;
            if (elliots(s)) {
                s->player = 1;
                light_request(&s->light, 0, CHOSEN_LIT, 127);
            }
            sfx_play(7, 1, 2);
        }
    }
    bool elliot = elliots(s);
    s->cam_yaw_wanted = elliot ? 0x6100 : (int16_t)0x9D00;
    light_request(&s->light, 0, elliot ? ELLIOT_LIT : CLARIS_LIT, 127);
    light_request(&s->light, 1, elliot ? CHOSEN_LIT : CLARIS_DIM, 127);
}

/* f_060C0C0A: each channel of the pictures' and clouds' colours, one step darker. */
static void darken(struct select *s)
{
    for (unsigned i = GLOW; i < GLOW + FADING; i++) {
        unsigned c = be16(s->bg.cram + 2 * i), out = 0;
        for (unsigned one = 1; one < 0x8000; one <<= 5)
            if (c & one * 31)
                out |= (c & one * 31) - one;
        store_be16(s->bg.cram + 2 * i, (uint16_t)out);
    }
    s->colours_changed = true;
}

static void show_place(struct select *s)
{
    if (s->shown_place == s->place)
        return;
    s->shown_place = s->place;
    set_colours(s, WINDOW, WINDOW_COLOURS + be16(sel(s, WINDOWS + 8 * (unsigned)s->place + 2, 2)) * 0x200u, BANK);
}

/* f_060C0460, and what takes its place once the screen is being left. */
static void step(struct select *s)
{
    switch (s->state) {
    case SELECT_CHOOSING:
        if (s->wait > 0) {
            s->wait--;
        } else {
            if (s->held)
                s->alone_for = ALONE;
            if (s->pressed & FRONT_B || --s->alone_for <= 0) {
                s->state = SELECT_TO_TITLE;
                s->wait = LEAVE_AFTER;
                front_fade_start(&s->fade, 0, -8, 32);
                sfx_play(7, 1, 3);
            } else if (s->pressed & (FRONT_LEFT | FRONT_RIGHT)) {
                int way = s->pressed & FRONT_RIGHT ? 1 : -1;
                s->place = (int8_t)next_open(s, (s->place + way) & (SELECT_PLACES - 1), way);
                sfx_play(7, 1, 1);
            }
        }
        s->record->place = s->place;
        s->grade = grade_of(s, stage_at(s, s->place) >> 1, s->record->best[stage_at(s, s->place) >> 1]);
        write_record(s);
        show_place(s);
        choose(s);
        break;
    case SELECT_TO_TITLE:
        if (s->wait-- <= 0)
            s->state = SELECT_DONE;
        else
            choose(s);
        break;
    case SELECT_CHOSEN:
        darken(s);
        if (--s->wait == 0)
            s->state = SELECT_DONE;
        break;
    default:
        break;
    }
}

/* f_060C03E0: the clouds go from their colours to a quarter less and back,
 * and the chosen dream's icon through its fourteen palettes. */
static void pulse(struct select *s)
{
    enum { GLOWS = 14, TICKS = 4 };
    s->glow = (s->glow + 1) % (GLOWS * TICKS);
    s->pulse = (uint16_t)(s->pulse + 128);
    if (s->state != SELECT_CHOOSING)
        return;
    int32_t sine, cosine;
    math_sincos_fx((int16_t)s->pulse, &sine, &cosine);
    int32_t light = sine + 0xC000;
    if (light < 0)
        light = 0;
    set_colours(s, CLOUD, CLOUD_COLOURS, BANK);
    for (unsigned i = CLOUD; light < 0x10000 && i < CLOUD + BANK; i++) {
        unsigned c = be16(s->bg.cram + 2 * i), out = 0;
        for (unsigned mask = 31; mask < 0x8000; mask <<= 5)
            out |= (unsigned)math_fxmul((int32_t)(c & mask), light) & mask;
        store_be16(s->bg.cram + 2 * i, (uint16_t)out);
    }
    set_colours(s, GLOW, GLOW_COLOURS + s->glow / TICKS * 0x200, BANK);
}

static void sprite(struct select *s, unsigned texture, unsigned pmod, unsigned colr, int x, int y, int z)
{
    struct vdp1_cmd c = { .ctrl = 0x1000, .pmod = (uint16_t)pmod, .colr = (uint16_t)colr, .xa = (int16_t)x, .ya = (int16_t)y };
    if (select_texture(s, texture, &c.srca, &c.size))
        vdp1_zsort_insert(&s->list, &c, z << 16);
}

/* f_060C0D38: sprites as {texture, control, mode, colours, x, y, z, 0}, up to a negative one. */
static void draw_sprites(struct select *s, uint32_t from)
{
    for (const uint8_t *e; (e = sel(s, from, 16)) && !(be16(e) & 0x8000); from += 16)
        sprite(s, be16(e), be16(e + 4), be16(e + 6), (int16_t)be16(e + 8), (int16_t)be16(e + 10), be16(e + 12));
}

/* f_060C0DF4, f_060C0ECC, f_060C0F48 */
static void draw_dreams(struct select *s)
{
    for (unsigned i = 0; i < SELECT_PLACES; i++) {
        const uint8_t *at = sel(s, ICON_PLACES + 4 * i, 4);
        if (s->open >> i & 1)
            sprite(s, ICON, SPRITE_MODE, (int)i == s->place ? ICON_CHOSEN : ICON_COLR, be16(at), be16(at + 2), ICON_Z);
    }
    const uint8_t *beam = sel(s, BEAMS + 8 * (unsigned)s->place, 8);
    const uint8_t *window = sel(s, WINDOWS + 8 * (unsigned)s->place, 8);
    sprite(s, be16(beam), SPRITE_MODE, BEAM_COLR, be16(beam + 4), be16(beam + 6), WINDOW_Z);
    draw_sprites(s, elliots(s) ? ELLIOT_NAME : CLARIS_NAME);
    sprite(s, be16(window), SPRITE_MODE, WINDOW_COLR, be16(window + 4), be16(window + 6), WINDOW_Z);
}

static void draw_star(struct select *s, const struct select_star *star)
{
    const uint8_t *e = star->anim.frame < 0 ? NULL : sel(s, STAR_FRAMES + 8 * (unsigned)star->anim.frame, 8);
    if (e && !(be16(e) & 0x8000))
        sprite(s, be16(e), STAR_MODE, STAR_COLOURS, star->x + (int16_t)be16(e + 2), star->y + (int16_t)be16(e + 4),
               be16(e + 6));
}

static struct model_render_ctx model_context(const struct select *s)
{
    return (struct model_render_ctx){
        .focal = 0x100, .far_clip = 0x03000000, .far_clip_obj = 0x03000000, .fog_near = 0x140, .fog_scale = 0x555,
        .model_tex_table = s->tex.model, .model_tex_count = s->tex.n_model };
}

/* func_0601E7C8: a six-sided bar, each side a letter, turned to the grade. */
static void step_badge(struct select *s, bool draws)
{
    if (s->grade < 0)
        return;
    const uint8_t *angle = sel(s, BADGE_ANGLES + 2 * (unsigned)s->grade, 2);
    const uint8_t *shading = sel(s, BADGE_SHADING + 4 * (unsigned)s->grade, 4), *h = sel(s, SELECT_BADGE_MODEL, 24);
    shading = shading ? sel(s, be32(shading), SHADING_BYTES) : NULL;
    if (!angle || !shading || !h)
        return;
    math_angle_step_toward(&s->badge_angle, (int16_t)be16(angle), 0x600);
    memcpy(s->vdp1 + BADGE_GOURAUD * 8, shading, SHADING_BYTES);
    if (!draws)
        return;
    struct model_raw m = { .num_points = be32(h + 4), .num_polygons = be32(h + 12) };
    m.points = sel(s, be32(h), m.num_points * 12);
    m.polygons = sel(s, be32(h + 8), m.num_polygons * 8);
    m.attrs = sel(s, be32(h + 16), m.num_polygons * 16);
    if (!m.points || !m.polygons || !m.attrs)
        return;
    struct model_render_ctx ctx = model_context(s);
    const struct model_obj_params params = { .gouraud_base = BADGE_GOURAUD };
    struct mtx_stack ms;
    mtx_init(&ms);
    mtx_push_identity(&ms);
    mtx_translate(&ms, 0, 0x00280000, 0x01000000);
    mtx_scale(&ms, 0x20000, 0x20000, 0x30000);
    mtx_rot_x(&ms, (int16_t)(s->badge_angle - 0x1000));
    poly_draw_model(&ctx, &ms, &s->list, &params, &m, (int32_t)0xFF200000, 0);
}

/* func_06045C0C: the camera, 64 units from a point between the children, turns to one or the other. */
static void view(const struct select *s, struct mtx_stack *ms, int16_t pitch)
{
    int32_t sp, cp, sy, cy;
    math_sincos_fx(pitch, &sp, &cp);
    math_sincos_fx(s->cam_yaw, &sy, &cy);
    int32_t x = 0x10300000 - math_fxmul(cp * 64, sy), y = 0x01F40000 - sp * 64, z = 0x10000000 - math_fxmul(cp * 64, cy);
    mtx_init(ms);
    mtx_push_identity(ms);
    mtx_rot_x(ms, pitch);
    mtx_rot_y(ms, (int16_t)-s->cam_yaw);
    mtx_translate(ms, -x, -y, -z);
}

static void step_children(struct select *s, bool draws)
{
    enum { PITCH = 0x0B00 };
    const uint8_t *motions = sel(s, MOTIONS, 0xC8 * 16);
    struct model_render_ctx ctx = model_context(s);
    struct player_draw_target target = { .ctx = &ctx, .zl = &s->list, .vram = s->vdp1, .vram_size = 0x80000 };
    struct mtx_stack ms;
    view(s, &ms, PITCH);
    for (unsigned k = 0; k < 2; k++) {
        struct select_child *c = &s->kids[k];
        unsigned slot = k == s->player ? 0 : 1;
        anim_step(&c->ps.anim, motions, s->files.plmot, s->files.plmot_size, &c->obj.b.rot_x, c->obj.b.rot_z,
                  be16(c->obj.b.work0 + 6));
        const struct player_draw_env env = {
            .mem = s->files.mem, .light_dir = s->light.dir[slot], .light_ramp = s->light.ramp[slot],
            .cam_yaw = s->cam_yaw, .cam_pitch = PITCH, .draw_pass = draws };
        if (draws)
            player_draw(&target, &env, &ms, &c->obj, &c->ps);
    }
}

/* What goes on whatever is chosen. */
static void decorate(struct select *s, bool draws)
{
    pulse(s);
    if (draws)
        draw_sprites(s, FRAME_SPRITES);
    for (unsigned i = 0; i < SELECT_STARS; i++) {
        struct select_star *star = &s->stars[i];
        if (star->script)
            front_anim_step(&star->anim, star->script);
        if (draws)
            draw_star(s, star);
    }
    front_fade_tick(&s->fade, draws);
}

void select_tick(struct select *s, uint16_t held, uint16_t pressed, bool draws)
{
    static const int32_t no_light[3];
    if (s->state == SELECT_DONE)
        return;
    if (draws)
        vdp1_zsort_begin(&s->list, s->cmds, s->next, SELECT_CMDS, SELECT_CMDS, 0, 3);
    math_angle_step_toward(&s->cam_yaw, s->cam_yaw_wanted, 0x200);
    step(s);
    if (draws)
        draw_dreams(s);
    step_children(s, draws);
    if (draws)
        light_tick(&s->light, 0, no_light);
    read_pad(s, held, pressed);
    step_badge(s, draws);
    decorate(s, draws);
}

static bool load_font(struct select *s)
{
    enum { FONT_BYTES = 0xD00, COLOURS = 0x50, FONT_VRAM = 0x51000, FIRST_COLOUR = 0x80 };
    const uint8_t *font = sel(s, FONT, FONT_BYTES), *colours = sel(s, FONT_COLOURS, COLOURS * 2);
    if (!font || !colours)
        return false;
    memcpy(s->bg.vram + FONT_VRAM, font, FONT_BYTES);
    memcpy(s->bg.cram + 2 * FIRST_COLOUR, colours, COLOURS * 2);
    return true;
}

bool select_start(struct select *s, const struct select_files *files, uint8_t *vdp2_vram, uint8_t *vdp1_vram,
                  uint8_t open, struct select_record *record)
{
    enum { MAP_NAMES = 0x400, CLOUD_BYTES = 0xBA00, WORD_BYTES = 0xE200 };
    memset(s, 0, sizeof *s);
    s->files = *files;
    s->bg.vram = vdp2_vram;
    s->vdp1 = vdp1_vram;
    s->open = open;
    s->record = record;
    memset(vdp2_vram, 0, FRONT_VRAM_SIZE);
    if (!open || files->backdrop_size < WORD_CHARS + WORD_BYTES ||
        files->pictures_size < GLOW_COLOURS + 14 * 0x200 || !front_bg_regs(&s->bg, files->mem, TITLE_REGS) ||
        !sel(s, STAGES, LETTERS + 0x60 - STAGES))
        return false;
    tex_boot(&s->tex, vdp1_vram, files->mem, 0);
    if (!load_font(s) || !load_textures(s))
        return false;
    memcpy(vdp2_vram + 0x60000, files->backdrop + WORD_CHARS, WORD_BYTES);
    memcpy(vdp2_vram + 0x70000, files->backdrop + CLOUD_CHARS, CLOUD_BYTES);
    set_registers(&s->bg);
    for (unsigned i = 0; i < MAP_NAMES; i++)
        store_be16(vdp2_vram + CLOUD_MAP + 2 * i, (uint16_t)(be16(files->pictures + 2 * i) + 0x7200));
    memset(vdp2_vram + WORD_MAP, 0x80, 0xE00);
    set_colours(s, CLOUD, CLOUD_COLOURS, BANK);
    set_colours(s, WINDOW, SPRITE_COLOURS, SPRITE_BANKS);
    add_stars(s);
    place_children(s);
    light_boot(&s->light, files->mem);
    light_start(&s->light);
    s->cam_yaw = s->cam_yaw_wanted = (int16_t)0x9D00;
    s->place = (int8_t)next_open(s, record->place & (SELECT_PLACES - 1), 1);
    s->shown_place = s->grade = s->stage = -1;
    s->wait = FIRST_WAIT;
    s->alone_for = ALONE;
    s->repeat_in = FIRST_REPEAT;
    front_fade_start(&s->fade, -256, 8, 32);
    s->fade.shown = -255;
    decorate(s, false);                  /* the rest of the tick the setup was in */
    return true;
}

unsigned select_draw(struct select *s, struct vdp1_cmd *out, unsigned max)
{
    uint16_t order[SELECT_CMDS];
    unsigned n = vdp1_zsort_end(&s->list, order, 0);
    for (unsigned i = 0; i < n && i < max; i++)
        out[i] = s->cmds[order[i]];
    return n < max ? n : max;
}

void select_line(const void *user, unsigned x, unsigned y, unsigned n, uint16_t *line)
{
    enum { WORDS = 2 };                  /* NBG2 */
    const struct select *s = user;
    front_bg_row(&s->bg, WORDS, x, y, n, line);
}
