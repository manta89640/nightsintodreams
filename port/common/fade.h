/* The whole picture going white or black, and the flashes: the VDP2's colour
 * offsets, moved a step at a time by small objects (asm/game/06032D4C.s,
 * 060330F4.s, 0603D82C.s). */
#ifndef PORT_COMMON_FADE_H
#define PORT_COMMON_FADE_H

#include <stdint.h>

#include "obj.h"

struct stage_play;

/* What is added to red, green and blue, -256 to 256 of 255: 0 black at the
 * least, white at the most. */
struct colour_offsets {
    int16_t a[3];            /* COAR, COAG, COAB (GBR+500) */
    int16_t b[3];            /* COBR, COBG, COBB (GBR+506) */
    uint16_t select;         /* CLOFSL (GBR+498): which layers take b */
};

/* Layers in select: NBG0, NBG1, NBG3, RBG0 and the back screen. What is left takes a:
 * NBG2 (the text) and the sprites, the 3D picture among them. */
#define OFFSET_B_BACKGROUNDS 0x3B

enum fade_id {
    FADE_OPENING,            /* from black, as a demo begins */
    FADE_START,              /* from white, as play begins */
    FADE_CUT,                /* from black, fast: the opening's cuts */
    FADE_TO_BLACK,           /* a demo's end */
    FADE_FLASH,              /* yellow */
    FADE_WHITENING,          /* the child and NiGHTS change places, and a mare is done */
    FADE_WHITE_OUT,          /* the time is up in a boss's stage */
    FADE_LAST_BLOW,          /* from white, fast: a boss is beaten */
    FADE_BACKGROUNDS,        /* the backgrounds alone go black: the dream's end */
};

struct obj_node *spawn_fade(struct stage_play *sp, enum obj_list_id list, enum fade_id which);

#endif
