/* The stage's VDP2 background layers with the 3D layer, as the game's
 * registers order and mix them: a back layer, and in three stages a layer the
 * game adds to the picture, behind the 3D layer or (Mystic Forest's mist)
 * over it. */
#ifndef PORT_DSI_SKY_H
#define PORT_DSI_SKY_H

#include <stdbool.h>

#include "common/sky_scroll.h"

void sky_init(void);
bool sky_load(unsigned vdp2_stage);   /* false if the stage has no back layer or no snapshot */
void sky_show(bool on);
/* Shows each layer's 352x224 Saturn window at its scroll, scaled to 256x192, from the
 * next vblank on: to be called as the 3D picture it goes with is sent. */
void sky_draw(const struct sky_scroll *s);

/* From the vblank thread (tint.c): the layers alone darker by sixteenths, with a flash over
 * the picture or without. The front one is left out meanwhile: a dot blends with one only. */
void sky_dim(unsigned sixteenths, bool flash);

/* After sky_load: leaves out what the added layer never lights (prg: the stage's overlay). */
void sky_clear_unlit(const uint8_t *prg, uint32_t prg_size, unsigned stage);

/* The colour RAM as the game has it (0x1000 bytes, big-endian), from the stage
 * as loaded: for sky_palette_update to write each tick. sky_draw sends the
 * added layer's colours on when they have changed. sky_cram_reset: as loaded
 * again, for a demo starting over. */
uint8_t *sky_cram(void);
void sky_cram_reset(void);

/* The vblank thread's time updating the layers (us, since boot) and its whole redraws. */
void sky_stats(unsigned *us, unsigned *fills);

#endif
