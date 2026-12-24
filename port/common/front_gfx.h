/* What the title, the dream select and the results have in common: the fades,
 * the sprites' animation scripts and the pad. */
#ifndef PORT_COMMON_FRONT_GFX_H
#define PORT_COMMON_FRONT_GFX_H

#include <stdbool.h>
#include <stdint.h>

/* GBR_PAD1_HELD's bits, which the game's code tests. */
enum {
    FRONT_UP = 0x01, FRONT_DOWN = 0x02, FRONT_LEFT = 0x04, FRONT_RIGHT = 0x08,
    FRONT_B = 0x10, FRONT_C = 0x20, FRONT_A = 0x40, FRONT_START = 0x80,
    FRONT_DIRECTIONS = 0x0F, FRONT_ANY_BUTTON = 0xF0,
};
uint16_t front_pad(uint32_t platform_buttons);

/* A colour offset on the whole picture (func_06033142): -256 black, 0 as it is.
 * It moves every tick from the one after its start; the picture gets it on
 * ticks that don't draw. */
struct front_fade {
    int16_t at, step, left;
    int16_t shown;
    bool starting;
};
void front_fade_start(struct front_fade *f, int from, int step, int ticks);
void front_fade_tick(struct front_fade *f, bool draws);

/* spr_anim_step (0x0601EF98) on a script of (frame, ticks) pairs, over again
 * at a negative frame. */
struct front_anim { uint8_t next, ticks; int16_t frame; };
void front_anim_step(struct front_anim *a, const uint8_t *script);

/* The front end's random numbers: each screen's own seed. */
uint32_t front_random(uint32_t *seed);

#endif
