#include "night_over.h"

#include <string.h>

#include "be.h"
#include "mtx.h"

/* In 0NIGHTS */
#define UPLOADS       0x06033AE0u        /* D_06033AE0 */
#define DEFAULT_REGS  0x0602D178u        /* vdp2_shadow_defaults */
#define OWN_REGS      0x06033CA0u        /* D_06033CA0: {value, place in the GBR block} until a negative place */
#define WORDS         0x060139A4u        /* {dots, how, size} */
#define OPENING       0x06033B58u        /* the words' corners, {x, y, size} each: the line, then open */
#define CLOSING       0x06033B70u        /* open, then gone */
/* In OVER.BIN */
#define SKY_NAMES     0x00200004u
#define WORDS_COLOURS 0x0020A1B4u

#define SKY_MAP       0x58000u
#define REGS_IN_GBR   0xE0u
#define WORDS_CRAM    0x200u

enum { SHOWN_FOR = 300, FADE_OUT = 128, OPEN = 256, OPEN_STEP = 2 };
enum { COLOFFSEL = 0x112, OFFSET_B = 0x11A };
enum { MIDDLE_X = 0xB0, MIDDLE_Y = 0x70 };

static bool own_registers(struct night_over *n)
{
    const uint8_t *defaults = gmem_at(n->mem, DEFAULT_REGS, FRONT_REGS_SIZE), *e;
    if (!defaults)
        return false;
    memcpy(n->bg.regs, defaults, FRONT_REGS_SIZE);
    for (uint32_t at = OWN_REGS; (e = gmem_at(n->mem, at, 4)) && !(be16(e + 2) & 0x8000); at += 4) {
        unsigned reg = be16(e + 2) - REGS_IN_GBR;
        if (reg < FRONT_REGS_SIZE)
            front_bg_set(&n->bg, reg, be16(e));
    }
    /* The fade is on the sky and the words; what is behind them stays white. */
    front_bg_set(&n->bg, COLOFFSEL, 0x3E);
    for (unsigned i = 0; i < 3; i++)
        front_bg_set(&n->bg, OFFSET_B + 2 * i, 0xFF);
    return e;
}

bool night_over_start(struct night_over *n, const struct gmem *mem, uint8_t *vdp2_vram, uint8_t *vdp1_vram)
{
    memset(n, 0, sizeof *n);
    n->mem = mem;
    n->bg.vram = vdp2_vram;
    n->setting_up = true;
    const uint8_t *sky = gmem_at(mem, SKY_NAMES, 0x800), *colours = gmem_at(mem, WORDS_COLOURS, 32);
    const uint8_t *words = gmem_at(mem, WORDS, 12);
    if (!sky || !colours || !words || !own_registers(n) || !front_bg_upload(&n->bg, mem, UPLOADS) ||
        !gmem_at(mem, OPENING, 48))
        return false;
    uint32_t size = be16(words + 8), bytes = (size >> 8) * (size & 0xFF) * 4;
    const uint8_t *dots = gmem_at(mem, be32(words), bytes);
    if (!dots)
        return false;
    memcpy(vdp1_vram + NIGHT_OVER_SRCA * 8, dots, bytes);
    front_bg_fill_page(&n->bg, SKY_MAP, sky, 0x4000, 32, 32);
    memcpy(n->bg.cram + WORDS_CRAM, colours, 32);
    front_fade_start(&n->fade, 256, -4, 64);
    n->fade.shown = 255;
    return true;
}

/* func_06033B0A, func_06033BA0, func_06033C2C */
void night_over_tick(struct night_over *n, uint16_t pressed)
{
    n->shows = false;
    if (n->setting_up) {
        n->setting_up = false;
        n->wait = SHOWN_FOR;
    } else if (n->done) {
        return;
    } else if (!n->leaving && ((pressed & FRONT_ANY_BUTTON) || n->wait <= 1)) {
        front_fade_start(&n->fade, -1, 2, FADE_OUT);
        n->leaving = true;
        n->wait = FADE_OUT;
        n->opened = 0;
    } else if (--n->wait <= 0) {
        n->done = true;
        return;
    } else {
        n->opened += n->opened < OPEN ? OPEN_STEP : 0;
        n->shows = true;
    }
    front_fade_tick(&n->fade, false);
}

unsigned night_over_draw(const struct night_over *n, struct vdp1_cmd *cmd)
{
    if (!n->shows)
        return 0;
    const uint8_t *from = gmem_at(n->mem, n->leaving ? CLOSING : OPENING, 48);
    int16_t at[8];
    for (unsigned i = 0; i < 8; i++) {
        const uint8_t *p = from + i / 2 * 6 + i % 2 * 2;
        int32_t a = (int16_t)be16(p), b = (int16_t)be16(p + 24);
        at[i] = (int16_t)(a + math_fxmul(b - a, n->opened << 8) + (i % 2 ? MIDDLE_Y : MIDDLE_X));
    }
    *cmd = (struct vdp1_cmd){
        .ctrl = 0x1002, .pmod = 0x0080, .colr = WORDS_CRAM / 2, .srca = NIGHT_OVER_SRCA,
        .size = be16(gmem_at(n->mem, WORDS + 8, 2)),
        .xa = at[0], .ya = at[1], .xb = at[2], .yb = at[3], .xc = at[4], .yc = at[5], .xd = at[6], .yd = at[7],
    };
    return 1;
}
