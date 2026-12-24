/* The title screen (game mode 3: func_06044DEC, func_060458E0): the city and
 * the logo, whose letters are holes that show falling sparks, NiGHTS' blinking
 * eyes, "press start button", and the demo that starts if nobody does. */
#ifndef PORT_COMMON_TITLE_H
#define PORT_COMMON_TITLE_H

#include <stdbool.h>
#include <stdint.h>

#include "front_bg.h"
#include "front_gfx.h"
#include "gmem.h"
#include "vdp1_cmd.h"

#define TITLE_W 704                      /* the picture is twice as fine across as the sprites */
#define TITLE_H 224
#define TITLE_SPARKS 192

enum title_state { TITLE_WAITING, TITLE_TO_SELECT, TITLE_TO_DEMO, TITLE_DONE };

struct title_spark {
    const uint8_t *frames, *script;
    struct front_anim anim;
    int16_t x;
    int32_t y;
    bool on;
};

/* A piece of the picture that has changed, in its own dots. */
struct title_change { uint16_t x, y, w, h; };

struct title {
    const struct gmem *mem;              /* 0NIGHTS, PLTEX and TITLE.BIN where the game has them */
    struct front_bg bg;
    uint8_t *vdp1;                       /* image of VDP1 VRAM */
    enum title_state state;
    int wait;                            /* ticks until the state after this one */
    int demo_in;                         /* ticks until the demo */
    uint32_t *seed;                      /* the game never resets it */
    int blink;
    unsigned prompt;
    struct front_fade fade;
    struct title_spark sparks[TITLE_SPARKS];
    unsigned first, n_sparks;            /* a ring: they fall in the order they come */
    struct title_change changes[2];
    unsigned n_changes;                  /* since the caller last set it to 0 */
};

/* mem must hold TITLE.BIN at 0x00200000 and PLTEX at 0x00280000; bg.vram and vdp1 are
 * the caller's. False if the files lack something. */
bool title_start(struct title *t, const struct gmem *mem, uint8_t *vdp2_vram, uint8_t *vdp1_vram, uint32_t *seed);
/* One 60 Hz tick. pressed: FRONT_ bits; draws: every other tick, the second of a picture. */
void title_tick(struct title *t, uint16_t pressed, bool draws);
/* The sparks as VDP1 commands, in drawing order. Returns how many. */
unsigned title_draw(const struct title *t, struct vdp1_cmd *cmds, unsigned max);

/* The picture's dots on a line, for front_shrink: clear where the sparks and the sky show. */
void title_line(const void *t, unsigned x, unsigned y, unsigned n, uint16_t *line);

/* The sparks' textures: 16x16 dots each, and the colour table of the brightest. */
enum { TITLE_TEXTURES = 21, TITLE_SPARK_CLUT = 0x3000 };
bool title_texture(const struct title *t, unsigned i, uint16_t *srca, uint16_t *size);

#endif
