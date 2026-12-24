/* The scroll screens of the title, the dream select and the results: VDP2
 * memory and registers as the game fills them, and their dots a row at a time. */
#ifndef PORT_COMMON_FRONT_BG_H
#define PORT_COMMON_FRONT_BG_H

#include <stdbool.h>
#include <stdint.h>

#include "gmem.h"

#define FRONT_VRAM_SIZE 0x80000u
#define FRONT_CRAM_SIZE 0x1000u
#define FRONT_REGS_SIZE 0x120u

/* Registers by their offset in the chip. */
enum {
    VDP2_RAMCTL = 0x0E, VDP2_BGON = 0x20, VDP2_CHCTLA = 0x28, VDP2_PNCN0 = 0x30, VDP2_PLSZ = 0x3A,
    VDP2_MPOFN = 0x3C, VDP2_MPABN0 = 0x40, VDP2_BKTA = 0xAC, VDP2_SPCTL = 0xE0, VDP2_CCCTL = 0xEC,
    VDP2_PRISA = 0xF0, VDP2_PRINA = 0xF8,
};

/* Where the game's addresses of these memories start. */
#define GAME_VDP2_VRAM 0x25E00000u
#define GAME_CRAM      0x060CA000u       /* the colour RAM's shadow */

struct front_bg {
    uint8_t *vram;                       /* FRONT_VRAM_SIZE, big-endian like the others */
    uint8_t cram[FRONT_CRAM_SIZE];
    uint8_t regs[FRONT_REGS_SIZE];
};

/* The registers as every screen starts (vdp2_shadow_defaults), then a table of
 * the game's: RAMCTL to MPOPRB, and PRISA to CCRLB. */
bool front_bg_regs(struct front_bg *bg, const struct gmem *mem, uint32_t table);
void front_bg_set(struct front_bg *bg, unsigned reg, uint16_t value);
uint16_t front_bg_reg(const struct front_bg *bg, unsigned reg);

/* The game's list of what goes where: {to, from, bytes} until a negative one,
 * then colours {to, from, count} until a negative one. What goes to work RAM is
 * left out: read it where it came from. */
bool front_bg_upload(struct front_bg *bg, const struct gmem *mem, uint32_t list);

/* vdp2_fill_map_1w (0x0602C204): fills a page of 32x32 pattern names with a
 * w x h piece, over and over, adding base to each. */
void front_bg_fill_page(struct front_bg *bg, uint32_t at, const uint8_t *names, unsigned base,
                        unsigned w, unsigned h);

/* n dots of NBG0-3 from (x, y) on: RGB555 with bit 15 set, 0 where it is clear. */
void front_bg_row(const struct front_bg *bg, unsigned screen, unsigned x, unsigned y, unsigned n, uint16_t *out);
/* The same as the dots' own numbers, of a 256-colour screen. */
void front_bg_dots(const struct front_bg *bg, unsigned screen, unsigned x, unsigned y, unsigned n, uint8_t *out);

/* The back screen's colour on a line. */
uint16_t front_bg_back(const struct front_bg *bg, unsigned y);

#endif
